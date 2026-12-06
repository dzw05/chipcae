#include "chipcae/solve/mixture.hpp"
#include "fvm_test_util.hpp"
#include "product_copper.hpp"
#include "product_k2_stress.hpp"
#include "product_pipeline.hpp"
#include "vem_prism.hpp"
#include "vem_prism_k2.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sys/resource.h>

using namespace fvm_test;
namespace pf = chipcae::solvers::fem::product;
namespace app = chipcae::solve;
namespace {
// tests/solve/product/test_thermoelastic.cpp:9, unchanged acceptance gates.
constexpr double kPatchDoor = 2e-8, kResidualDoor = 1e-7;
constexpr double kRelativeDoor = 1e-12, kRise = 3;

app::Material base_material() {
    app::Material m;
    m.id = "synthetic";
    m.E = 2;
    m.nu = .2;
    m.alpha = .01;
    return m;
}
app::Material metal_material() {
    auto m = base_material();
    m.id = "metal";
    m.E = 12;
    m.nu = .3;
    m.alpha = .002;
    return m;
}
app::RunInputs inputs(const mesh::HexMeshArrays& arrays, bool copper) {
    app::RunInputs in;
    in.linear.preconditioner = "gamg";
    in.materials.emplace("synthetic", base_material());
    in.materials.emplace("metal", metal_material());
    for (const auto& entry : arrays.attr_table.entries) {
        mesh::Layer layer;
        layer.name = entry.layer;
        layer.material = "synthetic";
        if (copper) {
            layer.copper.emplace();
            layer.copper->metal = "metal";
        }
        in.stack.layers.push_back(layer);
    }
    return in;
}
fv::ThermalResult heat(const fv::FvGrid& grid) {
    fv::ThermalResult t;
    t.T_cell.assign(grid.cv_volume.size(), kRise);
    t.T_face.assign(grid.faces.size(), kRise);
    return t;
}
pf::Problem block(const mesh::HexMeshArrays& arrays, const fv::FvGrid& grid, pf::Kind kind) {
    auto p = app::product::problem(inputs(arrays, false), arrays, nullptr, grid);
    for (auto& c : p.cells)
        c.kind = kind;
    return p;
}
double maximum(std::span<const double> v) {
    double result = 0;
    for (double x : v)
        result = std::max(result, std::abs(x));
    return result;
}
void relative(std::span<const double> got,
              std::span<const double> want,
              const std::string& context) {
    require(got.size() == want.size(), context + ": vector size");
    const double scale = maximum(want);
    require(scale > 0, context + ": nonzero reference");
    double error = 0;
    for (std::size_t i = 0; i < got.size(); ++i) {
        require(std::isfinite(got[i]) && std::isfinite(want[i]), context + ": finite entries");
        error = std::max(error, std::abs(got[i] - want[i]));
    }
    near(error, 0, kRelativeDoor * scale, 0, context);
}
std::vector<std::uint64_t> bits(const pf::Result& r) {
    std::vector<std::uint64_t> out{r.displacement.size(), r.temperature.size()};
    for (const auto* values : {&r.displacement, &r.temperature})
        for (double value : *values)
            out.push_back(std::bit_cast<std::uint64_t>(value));
    return out;
}
std::vector<std::uint64_t> no_c_bits(pf::Kind kind) {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "baseline grid");
    const auto p = block(arrays, grid, kind);
    return bits(take(pf::solve(grid, heat(grid), p), "no-C baseline solve"));
}
// Platform-specific baselines stay in the build directory. Capture before changing
// production, then check with exactly the same compiler/options/dependencies.
void baseline(const std::filesystem::path& path, bool write) {
    std::vector<std::uint64_t> got;
    for (auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2}) {
        auto values = no_c_bits(kind);
        got.insert(got.end(), values.begin(), values.end());
    }
    if (write) {
        require(!std::filesystem::exists(path), "never overwrite the pre-change baseline");
        std::ofstream out(path);
        for (auto value : got)
            out << value << '\n';
        require(out.good(), "write no-C baseline");
    } else {
        std::ifstream in(path);
        require(in.good(), "open pre-change no-C baseline");
        std::vector<std::uint64_t> want;
        std::uint64_t value;
        while (in >> value)
            want.push_back(value);
        require(in.eof(), "read complete no-C baseline");
        require(got == want, "every no-C displacement/temperature bit and vector length preserved");
    }
}
template <class F>
void timed(Suite& suite, const std::string& name, F&& body) {
    const auto start = std::chrono::steady_clock::now();
    suite.run(name, std::forward<F>(body));
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage");
    double rss = static_cast<double>(usage.ru_maxrss);
#ifdef __APPLE__
    rss /= 1024;
#endif
    std::cout << name << " wall_seconds="
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
              << " peak_rss_kib=" << rss << '\n';
}
void adapter_accepts_copper() {
    auto arrays = cube(1);
    arrays.copper_layer_of_layer = {0};
    arrays.copper_phi = {.5};
    const auto grid = take(fv::build_grid(arrays), "planar copper grid");
    const auto p = app::product::problem(inputs(arrays, true), arrays, nullptr, grid);
    require(p.cells.size() == 1, "planar metal copper produces a product cell");
}
// These cases catch dropped C/alpha3 tensors in the adapter, each kernel and
// product recovery, including the differing internal engineering shear orders.
using Tensor = std::array<double, 36>;
Tensor isotropic(double young, double poisson) {
    Tensor C{};
    const double mu = young / (2 * (1 + poisson));
    const double lambda = young * poisson / ((1 + poisson) * (1 - 2 * poisson));
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            C[6 * i + j] = lambda + (i == j ? 2 * mu : 0);
    for (std::size_t i = 3; i < 6; ++i)
        C[6 * i + i] = mu;
    return C;
}
template <class T>
void supply(T& material, const app::Constitutive& m) {
    material.C.emplace();
    for (std::size_t i = 0; i < 6; ++i)
        for (std::size_t j = 0; j < 6; ++j)
            (*material.C)[6 * i + j] = m.C(static_cast<int>(i), static_cast<int>(j));
    for (std::size_t i = 0; i < 3; ++i)
        material.alpha3[i] = m.alpha[static_cast<int>(i)];
}
void residual(const pf::Result& r) {
    require(r.zero_rhs || (r.reason > 0 && r.pc_used == "gamg"), "explicit GAMG converges");
    require(r.residual_norm <= kResidualDoor * r.rhs_norm, "multiplicative true residual");
}
void expansion(pf::Kind kind) {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "expansion grid");
    auto p = block(arrays, grid, kind);
    const auto m = app::mixture(base_material(), metal_material(), .5);
    require(std::abs(m.alpha[0] - m.alpha[2]) > kPatchDoor, "anisotropic thermal witness");
    for (auto& c : p.cells)
        supply(c.material, m);
    // Exactly six rigid-mode constraints from product::problem(), all compatible
    // with u_i=alpha_i*DeltaT*x_i; no exterior Dirichlet shell masks the load.
    const auto r = take(pf::solve(grid, heat(grid), p), "anisotropic free expansion");
    residual(r);
    double error = 0;
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        for (std::size_t d = 0; d < 3; ++d)
            error = std::max(error,
                             std::abs(r.displacement[3 * n + d] -
                                      m.alpha[static_cast<int>(d)] * kRise * r.nodes[n][d]));
    near(error, 0, kPatchDoor, 0, "anisotropic point/face-mean displacement");
    if (kind == pf::Kind::Prism2) {
        const auto gradients = take(pf::internal::k2_projected_gradients(p, r), "Prism2 recovery");
        for (const auto& g : gradients)
            for (std::size_t d = 0; d < 3; ++d) {
                near(g.mean[d],
                     m.alpha[static_cast<int>(d)] * kRise * g.center[d],
                     kPatchDoor,
                     0,
                     "recovered cell mean thermal load");
                for (std::size_t a = 0; a < 3; ++a)
                    for (std::size_t q = 0; q < 4; ++q)
                        near(g.grad[d][a][q],
                             d == a && q == 0 ? m.alpha[static_cast<int>(d)] * kRise : 0,
                             kPatchDoor,
                             0,
                             "recovered affine thermal gradient");
            }
    }
}
void product_equivalence(pf::Kind kind, bool alternate_scalar = false) {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "isotropic equivalence grid");
    const auto p = block(arrays, grid, kind);
    auto supplied = p;
    for (auto& c : supplied.cells) {
        c.material.C = isotropic(c.material.young, c.material.poisson);
        c.material.alpha3.fill(c.material.alpha);
        if (alternate_scalar) {
            c.material.young = 7;
            c.material.poisson = .3;
            c.material.alpha = .004;
        }
    }
    const auto want = take(pf::solve(grid, heat(grid), p), "scalar isotropic solve");
    const auto got = take(pf::solve(grid, heat(grid), supplied), "tensor isotropic solve");
    residual(want);
    residual(got);
    relative(got.displacement, want.displacement, "isotropic C displacement equivalence");
}
namespace vk = chipcae::fem::detail;
vk::PrismCellInput prism1() {
    vk::PrismCellInput cell;
    cell.vertices = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    cell.z0 = 0;
    cell.z1 = 1;
    cell.material = {2, .2, .01};
    cell.eta = 1;
    cell.delta_temperature = kRise;
    return cell;
}
vk::PrismK2Input prism2() {
    vk::PrismK2Input cell;
    cell.vertices = prism1().vertices;
    cell.z0 = 0;
    cell.z1 = 1;
    cell.young = 2;
    cell.poisson = .2;
    return cell;
}
std::vector<double> flatten(const mfem::DenseMatrix& matrix) {
    std::vector<double> out;
    for (int i = 0; i < matrix.Height(); ++i)
        for (int j = 0; j < matrix.Width(); ++j)
            out.push_back(matrix(i, j));
    return out;
}
void kernel_equivalence() {
    const auto scalar1 = prism1();
    auto tensor1 = scalar1;
    tensor1.C = isotropic(2, .2);
    tensor1.alpha3.fill(.01);
    const auto a = take(vk::prism_element(scalar1), "scalar Prism1");
    const auto b = take(vk::prism_element(tensor1), "tensor Prism1");
    relative(flatten(b.stiffness), flatten(a.stiffness), "Prism1 stiffness equivalence");
    relative({b.thermal_load.GetData(), static_cast<std::size_t>(b.thermal_load.Size())},
             {a.thermal_load.GetData(), static_cast<std::size_t>(a.thermal_load.Size())},
             "Prism1 thermal load equivalence");
    const auto scalar2 = prism2();
    auto tensor2 = scalar2;
    tensor2.C = isotropic(2, .2);
    tensor2.alpha3.fill(.01);
    const auto c = take(vk::prism_element_k2(scalar2), "scalar Prism2");
    const auto d = take(vk::prism_element_k2(tensor2), "tensor Prism2");
    relative(d.stiffness.values, c.stiffness.values, "Prism2 full stiffness equivalence");
    relative(d.condensed_stiffness.values,
             c.condensed_stiffness.values,
             "Prism2 condensed stiffness equivalence");
}
// Pure affine engineering shear gamma=1: u_component=x_derivative. Its
// integrated energy u^T K u is V*C_ss, without a factor of two. Unequal shear
// moduli expose the (xy,yz,xz) versus (yz,xz,xy) permutation.
void shear_energy(
    int order, std::size_t component, std::size_t derivative, int slot, bool anisotropic = true) {
    const auto mixture =
        app::mixture(base_material(), anisotropic ? metal_material() : base_material(), .5);
    double energy = 0, volume = 0;
    if (order == 1) {
        auto input = prism1();
        supply(input, mixture);
        const auto e = take(vk::prism_element(input), "anisotropic shear Prism1");
        std::vector<double> u(static_cast<std::size_t>(e.stiffness.Height()));
        for (std::size_t n = 0; n < 8; ++n) {
            const pf::Point x{input.vertices[n % 4][0], input.vertices[n % 4][1], n < 4 ? 0. : 1.};
            u[3 * n + component] = x[derivative];
        }
        for (std::size_t i = 0; i < u.size(); ++i)
            for (std::size_t j = 0; j < u.size(); ++j)
                energy += u[i] * e.stiffness(static_cast<int>(i), static_cast<int>(j)) * u[j];
        volume = e.volume;
    } else {
        auto input = prism2();
        supply(input, mixture);
        const auto e = take(vk::prism_element_k2(input), "anisotropic shear Prism2");
        std::vector<double> u(e.stiffness.rows);
        // For affine fields every normalized face/cell mean equals its centroid value.
        for (std::size_t n = 0; n < e.dof_points.size(); ++n)
            u[3 * n + component] = e.dof_points[n][derivative];
        for (std::size_t i = 0; i < u.size(); ++i)
            for (std::size_t j = 0; j < u.size(); ++j)
                energy += u[i] * e.stiffness(i, j) * u[j];
        volume = e.volume;
    }
    near(energy,
         volume * mixture.C(slot, slot),
         0,
         kRelativeDoor,
         "anisotropic engineering shear energy");
}
void hex_shear(std::size_t component, std::size_t derivative, int slot, bool anisotropic = true) {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "Hex27 shear grid");
    auto p = block(arrays, grid, pf::Kind::Hex27);
    const auto m =
        app::mixture(base_material(), anisotropic ? metal_material() : base_material(), .5);
    for (auto& c : p.cells) {
        supply(c.material, m);
        c.material.alpha3.fill(0);
        c.material.alpha = 0;
    }
    // u_c=x_d^2 is exactly representable by Q2; -div(C epsilon(u))_c=-2*C_ss.
    p.body = [=](const pf::Point&) {
        pf::Point f{};
        f[component] = -2 * m.C(slot, slot);
        return f;
    };
    p.essential = [=](const pf::Point& x, std::size_t d) -> std::optional<double> {
        if (x[0] == 0 || x[0] == 1 || x[1] == 0 || x[1] == 1 || x[2] == 0 || x[2] == 1)
            return d == component ? x[derivative] * x[derivative] : 0.;
        return std::nullopt;
    };
    const auto r = take(pf::solve(grid, heat(grid), p), "Hex27 anisotropic shear solve");
    residual(r);
    double error = 0;
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        for (std::size_t d = 0; d < 3; ++d) {
            const double want =
                d == component ? r.nodes[n][derivative] * r.nodes[n][derivative] : 0;
            error = std::max(error, std::abs(r.displacement[3 * n + d] - want));
        }
    near(error, 0, kPatchDoor, 0, "Hex27 Q2 shear patch");
}
void coupled_energy(int order) {
    // A positive-definite tensor with distinct normal/shear cross-couplings.
    // C = C_iso + v*v^T, so the independent energy oracle is the isotropic
    // energy plus (v.epsilon)^2. This detects permutations on either index.
    auto C = isotropic(2, .2);
    const std::array<double, 6> v{.1, .2, .3, .4, .5, .6};
    const std::array<double, 6> strain{.2, -.1, .3, .4, -.5, .6};
    for (std::size_t i = 0; i < 6; ++i)
        for (std::size_t j = 0; j < 6; ++j)
            C[6 * i + j] += v[i] * v[j];
    const auto value = [&](const pf::Point& x, std::size_t d) {
        if (d == 0)
            return strain[0] * x[0] + strain[5] * x[1] + strain[4] * x[2];
        if (d == 1)
            return strain[1] * x[1] + strain[3] * x[2];
        return strain[2] * x[2];
    };
    double got = 0, vol = 0;
    if (order == 1) {
        auto in = prism1();
        in.C = C;
        const auto e = take(vk::prism_element(in), "coupled C Prism1");
        std::vector<double> u(24);
        for (std::size_t n = 0; n < 8; ++n) {
            const pf::Point x{in.vertices[n % 4][0], in.vertices[n % 4][1], n < 4 ? 0. : 1.};
            for (std::size_t d = 0; d < 3; ++d)
                u[3 * n + d] = value(x, d);
        }
        for (std::size_t i = 0; i < u.size(); ++i)
            for (std::size_t j = 0; j < u.size(); ++j)
                got += u[i] * e.stiffness(static_cast<int>(i), static_cast<int>(j)) * u[j];
        vol = e.volume;
    } else {
        auto in = prism2();
        in.C = C;
        const auto e = take(vk::prism_element_k2(in), "coupled C Prism2");
        std::vector<double> u(e.stiffness.rows);
        for (std::size_t n = 0; n < e.dof_points.size(); ++n)
            for (std::size_t d = 0; d < 3; ++d)
                u[3 * n + d] = value(e.dof_points[n], d);
        for (std::size_t i = 0; i < u.size(); ++i)
            for (std::size_t j = 0; j < u.size(); ++j)
                got += u[i] * e.stiffness(i, j) * u[j];
        vol = e.volume;
    }
    const double mu = 2 / (2 * (1 + .2)), lambda = 2 * .2 / ((1 + .2) * (1 - 2 * .2));
    const double trace = strain[0] + strain[1] + strain[2];
    double want = lambda * trace * trace, rank_one = 0;
    for (std::size_t i = 0; i < 6; ++i) {
        want += (i < 3 ? 2 * mu : mu) * strain[i] * strain[i];
        rank_one += v[i] * strain[i];
    }
    near(got,
         vol * (want + rank_one * rank_one),
         0,
         kRelativeDoor,
         "full C normal/shear coupling energy");
}
void hex_coupling() {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "Hex27 coupling grid");
    auto p = block(arrays, grid, pf::Kind::Hex27);
    const auto m = app::mixture(base_material(), metal_material(), .5);
    for (auto& c : p.cells) {
        supply(c.material, m);
        c.material.alpha3.fill(0);
        c.material.alpha = 0;
    }
    // u=(xy,0,0), epsilon_xx=y, gamma_xy=x. Thus
    // -div(C epsilon)_y = -(C12+C66), with other body components zero.
    p.body = [=](const pf::Point&) -> pf::Point { return {0, -(m.C(0, 1) + m.C(5, 5)), 0}; };
    p.essential = [](const pf::Point& x, std::size_t d) -> std::optional<double> {
        if (x[0] == 0 || x[0] == 1 || x[1] == 0 || x[1] == 1 || x[2] == 0 || x[2] == 1)
            return d == 0 ? x[0] * x[1] : 0.;
        return std::nullopt;
    };
    const auto r = take(pf::solve(grid, heat(grid), p), "Hex27 normal coupling solve");
    residual(r);
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        for (std::size_t d = 0; d < 3; ++d)
            near(r.displacement[3 * n + d],
                 d == 0 ? r.nodes[n][0] * r.nodes[n][1] : 0,
                 kPatchDoor,
                 0,
                 "Hex27 mixed quadratic normal/shear patch");
}

mesh::cut::CutLayerArrays half_prisms(const mesh::HexMeshArrays& arrays) {
    mesh::cut::CutLayerArrays cut;
    auto& poly = cut.polyhedra.emplace();
    for (std::size_t e = 0; e < arrays.elem_gid.size(); ++e) {
        auto lo = vertex(arrays, e, 0), hi = vertex(arrays, e, 6);
        hi[0] = (lo[0] + hi[0]) / 2;
        for (const auto& ring : box_poly(lo, hi)) {
            for (auto point : ring) {
                poly.face_conn.push_back(static_cast<chipcae::Index>(poly.points.size() / 3));
                poly.points.insert(poly.points.end(), point.begin(), point.end());
            }
            poly.face_off.push_back(static_cast<chipcae::Index>(poly.face_conn.size()));
            poly.poly_faces.push_back(static_cast<chipcae::Index>(poly.face_off.size() - 2));
        }
        poly.poly_off.push_back(static_cast<chipcae::Index>(poly.poly_faces.size()));
        poly.parent_elem_gid.push_back(arrays.elem_gid[e]);
    }
    return cut;
}
struct LookupFixture {
    mesh::HexMeshArrays arrays = boxes({{0, 1, 2}, {0, 1}, {0, 1, 2, 3}}, true);
    fv::FvGrid grid;
    app::RunInputs in;
    LookupFixture() {
        // Two copper layers with reversed copper indexing and a non-copper spacer.
        arrays.copper_layer_of_layer = {1, -1, 0};
        arrays.copper_phi = {.125, .25, .75, .875};
        in = inputs(arrays, true);
        in.stack.layers[1].copper.reset();
        grid = take(fv::build_grid(arrays), "multi-layer lookup grid");
        // Permute only local element order, keeping the thermal CV order fixed.
        // A local-element/CV-based lookup now selects the wrong column.
        for (std::size_t e = 0; e < 3; ++e) {
            const auto other = 5 - e;
            std::swap(arrays.elem_gid[e], arrays.elem_gid[other]);
            std::swap(arrays.attribute[e], arrays.attribute[other]);
            for (std::size_t v = 0; v < 8; ++v)
                std::swap(arrays.hex[8 * e + v], arrays.hex[8 * other + v]);
        }
    }
};
void lookup_raw() {
    const LookupFixture f;
    for (const auto& item : std::array<std::array<double, 3>, 4>{
             {{0, 0, .75}, {0, 3, .875}, {2, 2, .125}, {2, 5, .25}}})
        near(app::product_copper_fraction(f.arrays,
                                          static_cast<std::size_t>(item[0]),
                                          static_cast<chipcae::Index>(item[1]),
                                          3,
                                          2),
             item[2],
             0,
             0,
             "exact copper-layer and parent-column lookup");
}
void lookup_missing() {
    const LookupFixture f;
    auto missing = f.arrays;
    missing.copper_phi.clear();
    near(app::product_copper_fraction(missing, 0, 3, 3, 2), 0, 0, 0, "missing map uses zero");
}
void lookup_adapter(pf::Kind kind, bool missing = false) {
    LookupFixture f;
    if (missing)
        f.arrays.copper_phi.clear();
    f.in.vem_order = kind == pf::Kind::Prism1 ? 1 : 2;
    const auto cut = half_prisms(f.arrays);
    const auto p =
        app::product::problem(f.in, f.arrays, kind == pf::Kind::Hex27 ? nullptr : &cut, f.grid);
    require(p.cells.size() == 6, "all copper and spacer parent cells retained");
    for (const auto& c : p.cells) {
        const auto gid = static_cast<std::size_t>(c.parent_elem_gid);
        require(c.kind == kind, "requested adapter cell order");
        require(
            f.grid.constituent_gid[static_cast<std::size_t>(f.grid.constituent_off[c.source_cv])] ==
                c.parent_elem_gid,
            "original thermal CV identity survives element permutation");
        if (gid % 3 == 1) {
            require(!c.material.C, "non-copper spacer keeps scalar material");
            continue;
        }
        const double fraction =
            missing ? 0 : (gid % 3 == 0 ? (gid < 3 ? .75 : .875) : (gid < 3 ? .125 : .25));
        const auto want = app::mixture(base_material(), metal_material(), fraction);
        require(c.material.C.has_value(), "copper adapter supplies full C");
        for (std::size_t i = 0; i < 6; ++i)
            for (std::size_t j = 0; j < 6; ++j)
                near((*c.material.C)[6 * i + j],
                     want.C(static_cast<int>(i), static_cast<int>(j)),
                     0,
                     kRelativeDoor,
                     "row-major mixture C from parent GID");
        for (std::size_t d = 0; d < 3; ++d)
            near(c.material.alpha3[d],
                 want.alpha[static_cast<int>(d)],
                 0,
                 kRelativeDoor,
                 "mixture alpha3 from parent GID");
        near(c.eta, kind == pf::Kind::Hex27 ? 1 : .5, 0, kRelativeDoor, "geometry eta retained");
    }
}
template <class F>
void input_error(F&& operation, int code, const std::string& message) {
    try {
        operation();
    } catch (const app::InputError& error) {
        require(error.code == code,
                "error code for '" + message + "': " + std::to_string(error.code));
        require(error.what() == message,
                "exact diagnostic: expected '" + message + "', got '" + error.what() + "'");
        return;
    }
    require(false, "expected rejection: " + message);
}
void endpoint(pf::Kind kind, double fraction) {
    auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "endpoint grid");
    // Product kernel equivalence uses conforming full cells. Adapter endpoint
    // construction is tested independently for both actual cut-prism orders.
    auto in = inputs(arrays, true);
    arrays.copper_layer_of_layer = {0};
    arrays.copper_phi.assign(4, fraction);
    auto p = app::product::problem(in, arrays, nullptr, grid);
    for (auto& c : p.cells)
        c.kind = kind;
    const auto got = take(pf::solve(grid, heat(grid), p), "copper endpoint solve");
    auto plain_arrays = arrays;
    plain_arrays.copper_layer_of_layer = {-1};
    plain_arrays.copper_phi.clear();
    auto plain = block(plain_arrays, grid, kind);
    const auto material = fraction == 0 ? base_material() : metal_material();
    for (auto& c : plain.cells)
        c.material = {material.E, material.nu, material.alpha};
    const auto want = take(pf::solve(grid, heat(grid), plain), "pure endpoint solve");
    residual(got);
    residual(want);
    relative(got.displacement, want.displacement, "copper endpoint displacement");
}

} // namespace
int main(int argc, char** argv) {
    PetscSession petsc(argc, argv);
    Suite suite;
    if (const auto* path = std::getenv("CHIPCAE_VEM_COPPER_BASELINE")) {
        const auto* requested_mode = std::getenv("CHIPCAE_VEM_COPPER_BASELINE_MODE");
        const std::string mode = requested_mode ? requested_mode : "check";
        timed(suite, mode, [&] {
            require(mode == "write" || mode == "check", "baseline mode");
            baseline(path, mode == "write");
        });
        return suite.finish();
    }
    timed(suite, "planar copper adapter", adapter_accepts_copper);
    for (auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2})
        timed(suite, "no-C bitwise repeat " + std::to_string(static_cast<int>(kind)), [&] {
            require(no_c_bits(kind) == no_c_bits(kind),
                    "no-C deterministic displacement/temperature");
        });
    timed(suite, "kernel isotropic full-C equivalence", kernel_equivalence);
    timed(suite, "raw parent-column copper lookup", lookup_raw);
    timed(suite, "raw missing-map lookup", lookup_missing);
    for (auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2}) {
        const auto label = std::to_string(static_cast<int>(kind));
        timed(
            suite, "isotropic C product equivalence " + label, [&] { product_equivalence(kind); });
        timed(suite, "supplied C overrides scalar material " + label, [&] {
            product_equivalence(kind, true);
        });
        timed(suite, "anisotropic free expansion " + label, [&] { expansion(kind); });
        timed(suite, "adapter parent-column mixture " + label, [&] { lookup_adapter(kind); });
        timed(suite, "adapter missing copper map " + label, [&] { lookup_adapter(kind, true); });
        for (double fraction : {0., 1.})
            timed(suite, "endpoint " + label + " f=" + std::to_string(fraction), [&] {
                endpoint(kind, fraction);
            });
    }
    struct Shear {
        std::size_t component, derivative;
        int slot;
        std::string name;
    };
    for (const auto& shear :
         std::array<Shear, 3>{{{1, 2, 3, "yz"}, {0, 2, 4, "xz"}, {0, 1, 5, "xy"}}}) {
        for (int order : {1, 2}) {
            timed(
                suite,
                "Prism" + std::to_string(order) + " scalar shear control " + shear.name,
                [&] { shear_energy(order, shear.component, shear.derivative, shear.slot, false); });
            timed(suite, "Prism" + std::to_string(order) + " shear energy " + shear.name, [&] {
                shear_energy(order, shear.component, shear.derivative, shear.slot);
            });
        }
        timed(suite, "Hex27 scalar shear control " + shear.name, [&] {
            hex_shear(shear.component, shear.derivative, shear.slot, false);
        });
        timed(suite, "Hex27 anisotropic shear " + shear.name, [&] {
            hex_shear(shear.component, shear.derivative, shear.slot);
        });
    }
    for (int order : {1, 2})
        timed(suite, "Prism" + std::to_string(order) + " coupled full-C energy", [&] {
            coupled_energy(order);
        });
    timed(suite, "Hex27 normal/shear coupling", hex_coupling);
    // These errors are inherited from FEM pipeline.cpp:731-753. Each case is
    // independent so one early copper rejection cannot hide the other failures.
    using Mutation = std::function<void(LookupFixture&)>;
    struct Invalid {
        std::string name, diagnostic;
        Mutation mutate;
    };
    const std::vector<Invalid> invalids{
        {"fraction count",
         "invalid copper map dimensions",
         [](auto& f) { f.arrays.copper_phi.pop_back(); }},
        {"mapping count",
         "invalid copper map dimensions",
         [](auto& f) { f.arrays.copper_layer_of_layer.pop_back(); }},
        {"missing mapping",
         "invalid copper map dimensions",
         [](auto& f) { f.arrays.copper_layer_of_layer.clear(); }},
        {"actual stack count",
         "invalid copper map dimensions",
         [](auto& f) {
             auto layer = f.in.stack.layers.front();
             layer.name = "unused";
             f.in.stack.layers.push_back(layer);
         }},
        {"actual copper count",
         "invalid copper map dimensions",
         [](auto& f) { f.in.stack.layers[1].copper = f.in.stack.layers[0].copper; }},
        {"negative GID",
         "invalid element gid for copper map",
         [](auto& f) {
             f.grid.constituent_gid[0] = -1;
             f.arrays.elem_gid.back() = -1;
         }},
        {"GID column overflow",
         "invalid element gid for copper map",
         [](auto& f) {
             f.grid.constituent_gid[0] = 6;
             f.arrays.elem_gid.back() = 6;
         }},
        {"negative copper mapping",
         "invalid copper layer mapping",
         [](auto& f) { f.arrays.copper_layer_of_layer[0] = -1; }},
        {"copper mapping overflow",
         "invalid copper layer mapping",
         [](auto& f) { f.arrays.copper_layer_of_layer[0] = 2; }},
        {"spacer mapped as copper",
         "invalid copper layer mapping",
         [](auto& f) { f.arrays.copper_layer_of_layer[1] = 0; }},
        {"missing map still validates mapping",
         "invalid copper layer mapping",
         [](auto& f) {
             f.arrays.copper_phi.clear();
             f.arrays.copper_layer_of_layer[0] = -1;
         }},
    };
    for (const auto& invalid : invalids)
        timed(suite, invalid.name, [&] {
            LookupFixture f;
            invalid.mutate(f);
            input_error([&] { (void)app::product::problem(f.in, f.arrays, nullptr, f.grid); },
                        chipcae::ErrorCode::INPUT_INVALID,
                        invalid.diagnostic);
        });
    for (double fraction : {-.01,
                            1.01,
                            std::numeric_limits<double>::quiet_NaN(),
                            std::numeric_limits<double>::infinity(),
                            -std::numeric_limits<double>::infinity()})
        timed(suite, "invalid inactive fraction " + std::to_string(fraction), [&] {
            LookupFixture f;
            // Only GID 0 is active, but invalid data in layer L2, column 1
            // must be found by the complete-array validation, as on FEM.
            f.grid.cv_volume = {1};
            f.grid.constituent_off = {0, 1};
            f.grid.constituent_gid = {0};
            f.arrays.copper_phi[1] = fraction;
            input_error([&] { (void)app::product::problem(f.in, f.arrays, nullptr, f.grid); },
                        chipcae::ErrorCode::INPUT_INVALID,
                        "invalid copper fraction");
        });
    for (const std::string field : {"role", "orientation"})
        timed(suite, "preserve copper guard " + field, [&] {
            LookupFixture f;
            // The permuted first parent belongs to L2.
            auto& copper = *f.in.stack.layers[2].copper;
            if (field == "role")
                copper.role = "via";
            else
                copper.orientation = "vertical";
            const std::string value = field == "role" ? "via" : "vertical";
            input_error([&] { (void)app::product::problem(f.in, f.arrays, nullptr, f.grid); },
                        chipcae::ErrorCode::INPUT_INVALID,
                        "INPUT_INVALID: layer L2 copper " + field + " " + value +
                            " not supported until solve-via-vertical-mixing");
        });
    timed(suite, "missing layer keeps original error", [&] {
        LookupFixture f;
        f.in.stack.layers[2].name = "absent";
        input_error([&] { (void)app::product::problem(f.in, f.arrays, nullptr, f.grid); },
                    chipcae::ErrorCode::CUT_UNSUPPORTED,
                    "vem/material: isotropic layer material required");
    });
    for (const auto& pair :
         std::array<std::pair<chipcae::Index, std::size_t>, 2>{{{-1, 3}, {6, 3}}})
        timed(suite, "lookup invalid GID " + std::to_string(pair.first), [&] {
            LookupFixture f;
            input_error(
                [&] {
                    (void)app::product_copper_fraction(f.arrays, 0, pair.first, pair.second, 2);
                },
                chipcae::ErrorCode::INPUT_INVALID,
                "invalid element gid for copper map");
        });
    for (const auto& dimensions : std::array<std::array<std::size_t, 2>, 2>{{{0, 2}, {3, 0}}})
        timed(suite,
              "lookup zero dimensions nz=" + std::to_string(dimensions[0]) +
                  " columns=" + std::to_string(dimensions[1]),
              [&] {
                  LookupFixture f;
                  input_error(
                      [&] {
                          (void)app::product_copper_fraction(
                              f.arrays, 0, 0, dimensions[0], dimensions[1]);
                      },
                      chipcae::ErrorCode::INPUT_INVALID,
                      "invalid copper map dimensions");
              });
    timed(suite, "lookup validates mapping before missing-map zero", [&] {
        LookupFixture f;
        f.arrays.copper_phi.clear();
        f.arrays.copper_layer_of_layer[0] = -2;
        input_error([&] { (void)app::product_copper_fraction(f.arrays, 0, 0, 3, 2); },
                    chipcae::ErrorCode::INPUT_INVALID,
                    "invalid copper layer mapping");
    });
    return suite.finish();
}
