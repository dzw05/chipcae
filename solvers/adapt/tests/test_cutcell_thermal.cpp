#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "common.hpp"

#include <algorithm>
#include <iomanip>
using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
namespace {
constexpr Vec3 tg{.3, -.2, .7};
double temperature(const Vec3& x) {
    return 2 + dot(tg, x);
}
Mesh fixture(bool hanging) {
    Geometry g;
    g.regions = {{1, {{{1, .2, .1}, .73}}}, {2, {}}};
    const std::array<std::vector<double>, 3> seed{{{0, .5, 1}, {0, .5, 1}, {0, .5, 1}}};
    auto bg = Background::create({}, seed, 10000);
    test::require(bool(bg), bg.error.c_str());
    if (hanging) {
        const Request request{bg.value->leaves().front().id, Split::Octree};
        test::require(bool(bg.value->refine({&request, 1})), "hanging thermal fixture");
    }
    auto mesh = build_mesh(*bg.value, g);
    test::require(bool(mesh), mesh.error.c_str());
    test::require(mesh.value->merged_count > 0, "thermal fixture must contain merges");
    return std::move(*mesh.value);
}
void patch() {
    const auto mesh = fixture(true);
    MechanicsProblem p;
    // E=2, nu=.25 -> mu=lambda=.8, C alpha I=.4 I.
    p.materials = {{1, {1, 2, .25, .1}}, {2, {1, 2, .25, .1}}};
    p.dirichlet = [](std::size_t, const Vec3& x, std::size_t d) -> std::optional<double> {
        for (double a : x)
            if (std::abs(a) < 1e-12 || std::abs(a - 1) < 1e-12)
                return d == 2 ? x[0] * x[0] : 0.;
        return std::nullopt;
    };
    p.body_force = [](const Vec3&, int) { return Vec3{.12, -.08, -1.32}; };
    p.temperature_gradient.assign(mesh.cells.size(), tg);
    for (const auto& c : mesh.cells)
        p.delta_temperature.push_back(temperature(c.centroid));
    HeatProblem hp;
    hp.materials = p.materials;
    hp.dirichlet = [](std::size_t, const Vec3& x, std::size_t) -> std::optional<double> {
        for (double a : x)
            if (std::abs(a) < 1e-12 || std::abs(a - 1) < 1e-12)
                return 293.15 + temperature(x);
        return std::nullopt;
    };
    const auto heat = solve_heat(mesh, hp);
    test::require(bool(heat), heat.error.c_str());
    test::require(bool(set_temperature(mesh, *heat.value, 293.15, p)), "actual k1 heat projection");
    auto s = k2::mechanics_state(mesh, p);
    test::require(bool(s), s.error.c_str());
    const auto& u = *s.value->field.quadratic;
    double error = 0;
    // Integral means of x^2 are evaluated from independent retained-piece quadrature.
    for (std::size_t i = 0; i < u.dofs.size(); ++i) {
        const auto& dof = u.dofs[i];
        const auto exact = [](const Vec3& x) { return x[0] * x[0]; };
        double value = exact(dof.point);
        if (dof.kind == k2::DofKind::FaceMean)
            value = k2::integrate_face(mesh, mesh.faces[dof.entity], exact) /
                    mesh.faces[dof.entity].area;
        if (dof.kind == k2::DofKind::CellMean)
            value = k2::integrate_cell(mesh, dof.entity, exact) / mesh.cells[dof.entity].volume;
        for (std::size_t d = 0; d < 3; ++d)
            error = std::max(error, std::abs(u.values[3 * i + d] - (d == 2 ? value : 0)));
    }
    std::cout << "affine thermal patch cells=" << mesh.cells.size()
              << " merged=" << mesh.merged_count << " DOF=" << u.free_dofs << " max_error=" << error
              << std::endl;
    test::require(error < 1e-9,
                  "affine thermal load must reproduce P2 on cut/merged/hanging cells");
    // E*alpha/(1-2nu)=.4 for BOTH different materials. With u=0,
    // sigma=-.4*T*I has continuous interface traction and f=.4*grad(T).
    // Using a global CTE would violate this analytic interface equilibrium.
    p.materials.at(2).young = 5;
    p.materials.at(2).expansion = .04;
    // mechanics_state applies coordinate constraints to edge/face/cell DOFs.
    p.dirichlet = [](std::size_t, const Vec3& x, std::size_t) -> std::optional<double> {
        for (double a : x)
            if (std::abs(a) < 1e-12 || std::abs(a - 1) < 1e-12)
                return 0.;
        return std::nullopt;
    };
    p.body_force = [](const Vec3&, int) { return Vec3{.12, -.08, .28}; };
    const auto heterogeneous = k2::mechanics_state(mesh, p);
    test::require(bool(heterogeneous), heterogeneous.error.c_str());
    double zero_error = 0;
    for (double value : heterogeneous.value->field.quadratic->values)
        zero_error = std::max(zero_error, std::abs(value));
    std::cout << "different material CTE thermal equilibrium max_error=" << zero_error << std::endl;
    test::require(zero_error < 1e-11, "per-material CTE in affine thermal load");
}
void purity() {
    auto mesh = fixture(true);
    std::size_t pieces = 0;
    for (const auto& c : mesh.cells) {
        test::require(!c.pieces.empty(), "cell has no retained pieces");
        for (auto id : c.pieces) {
            test::require(mesh.pieces[id].material == c.material,
                          "merge crossed material interface");
            ++pieces;
        }
    }
    test::require(pieces == mesh.pieces.size(), "all pieces retained once");
    const auto id = mesh.cells.front().pieces.front();
    mesh.pieces[id].material = mesh.cells.front().material == 1 ? 2 : 1;
    MechanicsProblem p;
    p.materials = {{1, {}}, {2, {}}};
    p.delta_temperature.assign(mesh.cells.size(), 1);
    p.dirichlet = rigid_constraints(mesh);
    test::require(!k2::mechanics_state(mesh, p), "k2 must reject mixed-material retained cell");
    test::require(!solve_mechanics(mesh, p), "k1 must reject mixed-material retained cell");
    std::cout << "material purity cells=" << mesh.cells.size() << " pieces=" << pieces
              << " merges=" << mesh.merged_count << " rejected corrupted k1/k2 cells" << std::endl;
}
} // namespace
int main(int argc, char** argv) {
    try {
        std::cout << std::setprecision(12);
        test::require(argc == 2, "thermal test mode required");
        if (std::string(argv[1]) == "purity")
            purity();
        else
            patch();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
