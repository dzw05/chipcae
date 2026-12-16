#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "fvm_test_util.hpp"

#include <chrono>
#include <optional>
#include <sys/resource.h>
#include <sys/time.h>

using fvm_test::cube;
using fvm_test::near;
using fvm_test::PetscSession;
using fvm_test::require;
using fvm_test::Suite;
using fvm_test::take;
using fvm_test::vertex;
namespace mesh = chipcae::mesh;
namespace fv = chipcae::solvers::fvm;
namespace pf = chipcae::solvers::fem::product;
namespace {
using Point = pf::Point;
using XY = std::array<double, 2>;
using Ring = std::vector<XY>;
using Matrix = std::array<Point, 3>; // displacement component, physical derivative
using Clock = std::chrono::steady_clock;
constexpr double young = 2, poisson = .3, alpha = .01, gz = 20;
constexpr double lambda = young * poisson / ((1 + poisson) * (1 - 2 * poisson));
constexpr double mu = young / (2 * (1 + poisson));
constexpr double nan = std::numeric_limits<double>::quiet_NaN();
const std::array<double, 3> gauss{(1 - std::sqrt(3.0 / 5)) / 2, .5, (1 + std::sqrt(3.0 / 5)) / 2};
constexpr std::array<double, 3> weights{5.0 / 18, 4.0 / 9, 5.0 / 18};

Point exact(Point x) {
    return {alpha * gz * x[0] * x[2],
            alpha * gz * x[1] * x[2],
            .5 * alpha * gz * (x[2] * x[2] - x[0] * x[0] - x[1] * x[1])};
}
Matrix exact_gradient(Point x) {
    return {{{alpha * gz * x[2], 0, alpha * gz * x[0]},
             {0, alpha * gz * x[2], alpha * gz * x[1]},
             {-alpha * gz * x[0], -alpha * gz * x[1], alpha * gz * x[2]}}};
}
Matrix stress(const Matrix& gradient, double z) {
    Matrix s{};
    const double trace = gradient[0][0] + gradient[1][1] + gradient[2][2];
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j) {
            s[i][j] = mu * (gradient[i][j] + gradient[j][i]);
            if (i == j)
                s[i][j] += lambda * trace - (3 * lambda + 2 * mu) * alpha * gz * z;
        }
    return s;
}
double stress_squared(const Matrix& gradient, double z) {
    double total = 0;
    for (const auto& row : stress(gradient, z))
        for (double s : row)
            total += s * s; // full tensor: each off-diagonal component occurs twice
    return total;
}

// Independent clipping of Cartesian footprints. Intersections are evaluated
// from the global edge's constant coordinate, independent of edge traversal.
Ring clip_square(double x0, double y0, double h, double c) {
    const Ring square{{x0, y0}, {x0 + h, y0}, {x0 + h, y0 + h}, {x0, y0 + h}};
    Ring out;
    for (std::size_t i = 0; i < square.size(); ++i) {
        auto a = square[i], b = square[(i + 1) % square.size()];
        const double fa = a[0] + .5 * a[1] - c, fb = b[0] + .5 * b[1] - c;
        if (fa < 0)
            out.push_back(a);
        if ((fa < 0 && fb > 0) || (fa > 0 && fb < 0)) {
            if (std::abs(a[0] - b[0]) < h / 2)
                out.push_back({a[0], 2 * (c - a[0])});
            else
                out.push_back({c - .5 * a[1], a[1]});
        }
    }
    return out;
}
double area(const Ring& ring) {
    if (ring.size() < 3)
        return 0;
    long double sum = 0;
    const auto origin = ring.front();
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const auto a = ring[i], b = ring[(i + 1) % ring.size()];
        const long double ax = static_cast<long double>(a[0]) - origin[0];
        const long double ay = static_cast<long double>(a[1]) - origin[1];
        const long double bx = static_cast<long double>(b[0]) - origin[0];
        const long double by = static_cast<long double>(b[1]) - origin[1];
        sum += ax * by - ay * bx;
    }
    return static_cast<double>(sum / 2);
}
struct Footprint {
    Ring ring;
    bool cut = false;
    double eta = 0;
};
struct Geometry {
    int n{}, j = -1;
    double h{}, c{};
    std::vector<Footprint> columns;
};
Geometry select_geometry(int n) {
    const double h = 1.0 / n;
    for (int j = 0; j < 64; ++j) {
        const double c = .7 + j * h / 64;
        bool away = true;
        for (int iy = 0; iy <= n; ++iy)
            for (int ix = 0; ix <= n; ++ix)
                away &= std::abs(ix * h + .5 * iy * h - c) / std::sqrt(1.25) > 1e-12;
        if (!away)
            continue;
        Geometry g{n, j, h, c, {}};
        double min_eta = 1;
        for (int iy = 0; iy < n; ++iy)
            for (int ix = 0; ix < n; ++ix) {
                auto ring = clip_square(ix * h, iy * h, h, c);
                const double eta = area(ring) / (h * h);
                const bool cut = !ring.empty() && (ix + 1) * h + .5 * (iy + 1) * h > c;
                if (cut)
                    min_eta = std::min(min_eta, eta);
                g.columns.push_back({std::move(ring), cut, eta});
            }
        if (min_eta >= .01 && min_eta <= .05)
            return g;
    }
    throw std::runtime_error("no prescribed c candidate satisfies eta and vertex-distance gates");
}

struct Basis {
    std::array<double, 27> value{};
    std::array<Point, 27> gradient{};
};
Basis q2_basis(Point t, Point lengths) {
    std::array<Point, 3> l{}, dl{};
    for (std::size_t d = 0; d < 3; ++d) {
        const double x = t[d];
        l[d] = {2 * (x - .5) * (x - 1), 4 * x * (1 - x), 2 * x * (x - .5)};
        dl[d] = {(4 * x - 3) / lengths[d], (4 - 8 * x) / lengths[d], (4 * x - 1) / lengths[d]};
    }
    Basis b;
    for (std::size_t k = 0; k < 3; ++k)
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t i = 0; i < 3; ++i) {
                const auto a = i + 3 * j + 9 * k;
                b.value[a] = l[0][i] * l[1][j] * l[2][k];
                b.gradient[a] = {dl[0][i] * l[1][j] * l[2][k],
                                 l[0][i] * dl[1][j] * l[2][k],
                                 l[0][i] * l[1][j] * dl[2][k]};
            }
    return b;
}
Matrix q2_gradient(const std::vector<Point>& values, const Basis& basis) {
    require(values.size() == 27, "Q2 gradient needs 27 values");
    Matrix g{};
    for (std::size_t a = 0; a < 27; ++a)
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t d = 0; d < 3; ++d)
                g[i][d] += values[a][i] * basis.gradient[a][d];
    return g;
}
std::vector<Point> hex_nodes(Point lo, Point hi) {
    std::vector<Point> out;
    for (int k = 0; k < 3; ++k)
        for (int j = 0; j < 3; ++j)
            for (int i = 0; i < 3; ++i)
                out.push_back({lo[0] + (hi[0] - lo[0]) * i / 2,
                               lo[1] + (hi[1] - lo[1]) * j / 2,
                               lo[2] + (hi[2] - lo[2]) * k / 2});
    return out;
}
std::vector<Point> prism_nodes(const pf::Cell& cell) {
    std::vector<Point> out;
    for (double z : {cell.z0, cell.z1})
        for (auto xy : cell.footprint)
            out.push_back({xy[0], xy[1], z});
    return out;
}

// Small independent least-squares oracle: centred/scaled coordinates and
// reorthogonalized modified Gram-Schmidt QR, using every prism vertex.
Matrix affine_gradient(const std::vector<Point>& nodes, const std::vector<Point>& values) {
    require(nodes.size() >= 4 && nodes.size() == values.size(), "affine fit sizes");
    using Wide = long double;
    std::array<Wide, 3> center{}, scale{};
    for (const auto& x : nodes)
        for (std::size_t d = 0; d < 3; ++d)
            center[d] += static_cast<Wide>(x[d]) / nodes.size();
    for (const auto& x : nodes)
        for (std::size_t d = 0; d < 3; ++d)
            scale[d] = std::max(scale[d], std::abs(x[d] - center[d]));
    for (auto s : scale)
        require(s > 0, "nondegenerate affine-fit scale");
    std::array<std::vector<Wide>, 4> q;
    for (auto& col : q)
        col.resize(nodes.size());
    for (std::size_t a = 0; a < nodes.size(); ++a) {
        q[0][a] = 1;
        for (std::size_t d = 0; d < 3; ++d)
            q[d + 1][a] = (nodes[a][d] - center[d]) / scale[d];
    }
    std::array<std::array<Wide, 4>, 4> r{};
    for (std::size_t j = 0; j < 4; ++j) {
        for (int pass = 0; pass < 2; ++pass)
            for (std::size_t i = 0; i < j; ++i) {
                Wide dot = 0;
                for (std::size_t a = 0; a < nodes.size(); ++a)
                    dot += q[i][a] * q[j][a];
                r[i][j] += dot;
                for (std::size_t a = 0; a < nodes.size(); ++a)
                    q[j][a] -= dot * q[i][a];
            }
        for (auto x : q[j])
            r[j][j] += x * x;
        r[j][j] = std::sqrt(r[j][j]);
        require(r[j][j] > 1e-14L, "full-rank affine-fit QR");
        for (auto& x : q[j])
            x /= r[j][j];
    }
    Matrix gradient{};
    for (std::size_t d = 0; d < 3; ++d) {
        std::array<Wide, 4> coeff{};
        for (std::size_t j = 0; j < 4; ++j)
            for (std::size_t a = 0; a < nodes.size(); ++a)
                coeff[j] += q[j][a] * values[a][d];
        for (int j = 3; j >= 0; --j) {
            for (int k = j + 1; k < 4; ++k)
                coeff[j] -= r[j][k] * coeff[k];
            coeff[j] /= r[j][j];
        }
        for (std::size_t k = 0; k < 3; ++k)
            gradient[d][k] = static_cast<double>(coeff[k + 1] / scale[k]);
    }
    return gradient;
}
void check_affine(const pf::Cell& cell) {
    constexpr Matrix prescribed{{{.4, -.2, .7}, {-.3, .6, .1}, {.2, -.5, .8}}};
    const auto nodes = prism_nodes(cell);
    std::vector<Point> values;
    for (auto x : nodes) {
        Point u{.13, -.27, .31};
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t d = 0; d < 3; ++d)
                u[i] += prescribed[i][d] * x[d];
        values.push_back(u);
    }
    const auto got = affine_gradient(nodes, values);
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t d = 0; d < 3; ++d)
            near(got[i][d], prescribed[i][d], 1e-10, 5.5e-6, "affine gradient self-check");
}
void oracle_self_checks() {
    std::uint64_t seed = 0x4719a23bULL;
    auto uniform = [&] {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<double>(seed >> 11) * 0x1.0p-53;
    };
    double max_stress = 0;
    for (int a = 0; a < 50; ++a) {
        const Point x{.1 + .2 * uniform(), .1 + .2 * uniform(), .1 + .8 * uniform()};
        Matrix gradient{};
        for (std::size_t d = 0; d < 3; ++d) {
            auto lo = x, hi = x;
            lo[d] -= 1e-5;
            hi[d] += 1e-5;
            const auto u0 = exact(lo), u1 = exact(hi);
            for (std::size_t i = 0; i < 3; ++i)
                gradient[i][d] = (u1[i] - u0[i]) / 2e-5;
        }
        for (auto row : stress(gradient, x[2]))
            for (double s : row)
                max_stress = std::max(max_stress, std::abs(s));
    }
    std::cout << "oracle max_fd_stress=" << max_stress << '\n';
    require(max_stress <= 1e-10, "50-point central-difference stress <= 1e-10");
    const Point lo{.2, .1, .3}, lengths{.25, .125, .5}, hi{.45, .225, .8};
    const auto nodes = hex_nodes(lo, hi);
    std::vector<Point> values;
    for (auto x : nodes)
        values.push_back(exact(x));
    for (auto t : {Point{.17, .42, .83}, Point{0, .5, 1}, Point{.63, .23, .39}}) {
        const auto b = q2_basis(t, lengths);
        double sum = 0;
        Point grad_sum{};
        for (std::size_t a = 0; a < 27; ++a) {
            sum += b.value[a];
            for (std::size_t d = 0; d < 3; ++d)
                grad_sum[d] += b.gradient[a][d];
        }
        near(sum, 1, 1e-13, 0, "Q2 partition of unity");
        for (double g : grad_sum)
            near(g, 0, 1e-12, 0, "Q2 zero gradient sum");
        Point x{};
        for (std::size_t d = 0; d < 3; ++d)
            x[d] = lo[d] + lengths[d] * t[d];
        const auto got = q2_gradient(values, b), want = exact_gradient(x);
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t d = 0; d < 3; ++d)
                near(got[i][d], want[i][d], 1e-12, 0, "Q2 quadratic displacement gradient");
    }
    pf::Cell regular;
    regular.footprint = {{.1, .2}, {.6, .2}, {.6, .7}, {.1, .7}};
    regular.z0 = .3;
    regular.z1 = .55;
    check_affine(regular);
}

struct Errors {
    double u = nan, sigma = nan, vem = nan;
};
Errors
integrate_errors(const fv::FvGrid& grid, const pf::Problem& problem, const pf::Result& result) {
    require(result.cell_nodes.size() == problem.cells.size(), "cell-node map size");
    require(result.displacement.size() == 3 * result.nodes.size(), "node-major displacement size");
    long double displacement2 = 0, stress2 = 0, vem2 = 0;
    for (std::size_t cv = 0; cv < problem.cells.size(); ++cv) {
        const auto& c = problem.cells[cv];
        const auto& ids = result.cell_nodes[cv];
        const bool hex = c.kind == pf::Kind::Hex27;
        const Point lo{c.footprint.front()[0], c.footprint.front()[1], c.z0};
        const Point hi{hex ? c.footprint[2][0] : 0, hex ? c.footprint[2][1] : 0, c.z1};
        const auto expected_nodes = hex ? hex_nodes(lo, hi) : prism_nodes(c);
        require(ids.size() == expected_nodes.size(), "cell node count");
        std::vector<Point> nodes, values;
        long double nodal2 = 0;
        for (std::size_t a = 0; a < ids.size(); ++a) {
            require(ids[a] < result.nodes.size(), "valid cell node index");
            const auto x = result.nodes[ids[a]];
            for (std::size_t d = 0; d < 3; ++d)
                near(x[d], expected_nodes[a][d], 1e-14, 0, "returned cell node ordering");
            Point u{};
            const auto want = exact(x);
            for (std::size_t d = 0; d < 3; ++d) {
                u[d] = result.displacement[3 * ids[a] + d];
                require(std::isfinite(u[d]), "finite recovered displacement");
                const long double error = u[d] - want[d];
                nodal2 += error * error;
            }
            nodes.push_back(x);
            values.push_back(u);
        }
        displacement2 += grid.cv_volume[cv] * nodal2 / ids.size();
        if (hex) {
            const Point lengths{hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
            for (std::size_t k = 0; k < 3; ++k)
                for (std::size_t j = 0; j < 3; ++j)
                    for (std::size_t i = 0; i < 3; ++i) {
                        const auto gradient =
                            q2_gradient(values, q2_basis({gauss[i], gauss[j], gauss[k]}, lengths));
                        stress2 += grid.cv_volume[cv] * weights[i] * weights[j] * weights[k] *
                                   stress_squared(gradient, lo[2] + lengths[2] * gauss[k]);
                    }
        } else {
            const auto gradient = affine_gradient(nodes, values);
            // Degree-two triangle quadrature in each fan triangle, tensor
            // three-point Gauss in z. Thermal stress uses the physical z_q.
            constexpr std::array<std::array<double, 3>, 3> bary{{{2.0 / 3, 1.0 / 6, 1.0 / 6},
                                                                 {1.0 / 6, 2.0 / 3, 1.0 / 6},
                                                                 {1.0 / 6, 1.0 / 6, 2.0 / 3}}};
            for (std::size_t t = 1; t + 1 < c.footprint.size(); ++t) {
                const std::array<XY, 3> tri{c.footprint[0], c.footprint[t], c.footprint[t + 1]};
                const double triangle_area = area(Ring(tri.begin(), tri.end()));
                require(triangle_area > 0, "positive CCW footprint fan triangle");
                for (const auto& b : bary)
                    for (std::size_t k = 0; k < 3; ++k) {
                        Point x{0, 0, c.z0 + (c.z1 - c.z0) * gauss[k]};
                        for (std::size_t a = 0; a < 3; ++a)
                            for (std::size_t d = 0; d < 2; ++d)
                                x[d] += b[a] * tri[a][d];
                        const double contribution = triangle_area / 3 * (c.z1 - c.z0) * weights[k] *
                                                    stress_squared(gradient, x[2]);
                        stress2 += contribution;
                        vem2 += contribution;
                    }
            }
        }
    }
    return {std::sqrt(static_cast<double>(displacement2)),
            std::sqrt(static_cast<double>(stress2)),
            std::sqrt(static_cast<double>(vem2))};
}

struct Gates {
    std::string failures;
    void check(bool ok, const std::string& message) {
        if (!ok) {
            failures += message + '\n';
            std::cerr << "ESCALATE gate: " << message << '\n';
        }
    }
    void finish() const { require(failures.empty(), failures); }
};
struct Level {
    int n{};
    double h{}, c = nan;
    int j = -1;
    std::size_t prisms = 0, dofs = 0, free_dofs = 0;
    double min_eta = nan, max_eta = nan;
    std::array<std::size_t, 5> eta_bins{};
    double volume_error = nan, max_cv_volume_error = nan;
    double cell_temperature_error = nan, point_temperature_error = nan, rise_error = nan;
    double thermal_residual = nan, residual = nan, rhs = nan, seconds = nan;
    int iterations = 0;
    std::size_t slave_checked = 0;
    double slave_deviation = nan;
    std::optional<Errors> errors;
    void print() const {
        const auto e = errors.value_or(Errors{});
        std::cout << "level N=" << n << " h=" << h << " c=" << c << " j=" << j
                  << " Prism1=" << prisms << " eta_min=" << min_eta << " eta_max=" << max_eta
                  << " eta_bins_[0,.05,.1,.25,.5,1]=";
        for (auto count : eta_bins)
            std::cout << count << ',';
        std::cout << " volume_rel=" << volume_error << " max_cv_volume_rel=" << max_cv_volume_error
                  << " dofs=" << dofs << " free_dofs=" << free_dofs << " iterations=" << iterations
                  << " max_Tcell=" << cell_temperature_error
                  << " max_Tq=" << point_temperature_error << " max_deltaTq=" << rise_error
                  << " thermal_residual=" << thermal_residual << " residual=" << residual
                  << " rhs_norm=" << rhs << " slave_checked=" << slave_checked
                  << " slave_deviation=" << slave_deviation << " e_u=" << e.u
                  << " e_sigma=" << e.sigma << " e_sigma_VEM=" << e.vem
                  << " solve_seconds=" << seconds << std::endl;
    }
};
void solve_level(Level& level) {
    const auto g = select_geometry(level.n);
    level.h = g.h;
    level.c = g.c;
    level.j = g.j;
    // Const overload preserves background identities; the retained FV grid
    // supplies the only ordering used below for cells, capacities and volumes.
    const auto arrays = cube(g.n);
    mesh::cut::CutGeometry geometry;
    geometry.planes.push_back({1, {1, .5, 0}, g.c});
    mesh::cut::CutOptions options;
    options.small_sub_vf = 0;
    options.quad_degree = 2;
    const auto cut = take(mesh::cut::build_cut_layer(arrays, geometry, options), "cut layer");
    const auto grid = take(fv::build_grid(arrays, &cut), "retained cut FV grid");
    require(!grid.cv_volume.empty(), "nonempty retained FV grid");
    pf::Problem problem;
    problem.preconditioner = "boomeramg";
    problem.reference_temperature = 300;
    problem.rtol = 1e-13;
    problem.body = nullptr;
    problem.heat_capacity.assign(grid.cv_volume.size(), 1);
    problem.essential = [](const Point& x, std::size_t d) -> std::optional<double> {
        if (std::abs(x[2]) <= 1e-12)
            return exact(x)[d];
        return std::nullopt;
    };
    long double volume = 0;
    level.min_eta = 1;
    level.max_eta = 0;
    level.max_cv_volume_error = 0;
    for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
        require(grid.cv_elem[cv] >= 0 &&
                    static_cast<std::size_t>(grid.cv_elem[cv]) < arrays.elem_gid.size(),
                "valid retained parent element");
        const auto e = static_cast<std::size_t>(grid.cv_elem[cv]);
        const auto lo = vertex(arrays, e, 0), hi = vertex(arrays, e, 6);
        const auto ix = static_cast<std::size_t>(std::llround(lo[0] / g.h));
        const auto iy = static_cast<std::size_t>(std::llround(lo[1] / g.h));
        const auto& footprint = g.columns.at(iy * static_cast<std::size_t>(g.n) + ix);
        require(footprint.ring.size() >= 3, "retained CV has independent nonempty footprint");
        pf::Cell cell;
        cell.kind = footprint.cut ? pf::Kind::Prism1 : pf::Kind::Hex27;
        cell.footprint = footprint.ring;
        cell.z0 = lo[2];
        cell.z1 = hi[2];
        cell.eta = footprint.eta;
        cell.material = {young, poisson, alpha};
        cell.source_cv = cv;
        cell.parent_elem_gid = grid.cv_elem_gid[cv];
        problem.cells.push_back(cell);
        const double want_volume = area(cell.footprint) * (cell.z1 - cell.z0);
        require(want_volume > 0 && std::isfinite(grid.cv_volume[cv]),
                "positive independent CV volume and finite grid volume");
        const double error = std::abs(grid.cv_volume[cv] - want_volume) / want_volume;
        level.max_cv_volume_error = std::max(level.max_cv_volume_error, error);
        volume += grid.cv_volume[cv];
        if (footprint.cut) {
            ++level.prisms;
            level.min_eta = std::min(level.min_eta, cell.eta);
            level.max_eta = std::max(level.max_eta, cell.eta);
            const auto bin = cell.eta < .05   ? 0
                             : cell.eta < .1  ? 1
                             : cell.eta < .25 ? 2
                             : cell.eta < .5  ? 3
                                              : 4;
            ++level.eta_bins[bin];
            check_affine(cell); // includes every selected sliver, at its physical z
        }
    }
    level.volume_error = static_cast<double>(std::abs(volume - (g.c - .25)) / (g.c - .25));
    require(level.max_cv_volume_error <= 1e-12, "every CV independent relative volume <= 1e-12");
    require(level.volume_error <= 1e-12, "total relative volume vs c-.25 <= 1e-12");
    require(level.prisms > 0 && level.min_eta >= .01 && level.min_eta <= .05 &&
                level.eta_bins[0] > 0,
            "selected Prism1 eta range and sliver presence");
    std::size_t embedded = 0;
    for (const auto& f : grid.faces)
        if (f.side == 6) {
            ++embedded;
            require(f.area > 0 && std::abs(f.area_vector[2]) <= 1e-12 * f.area,
                    "embedded face has horizontal normal");
        }
    require(embedded > 0, "free embedded faces exist");
    fv::ThermalProblem heat;
    heat.k.assign(grid.cv_volume.size(), {1, 1, 1});
    heat.q_vol.assign(grid.cv_volume.size(), 0);
    heat.T_ref = 300;
    heat.rtol = 1e-13;
    heat.preconditioner = "jacobi";
    for (const auto& target : {std::string("face:zmin"), std::string("face:zmax")}) {
        fv::ThermalBc bc{};
        bc.kind = fv::ThermalBc::Kind::Dirichlet;
        bc.target = target;
        bc.T = target == "face:zmin" ? 300 : 320;
        heat.bcs.push_back(bc);
    }
    Gates gates;
    const auto thermal = take(fv::solve_thermal(grid, arrays, heat, chipcae::Communicator::world()),
                              "FVM linear thermal solve");
    require(thermal.T_cell.size() == grid.cv_volume.size(), "thermal CV size");
    level.cell_temperature_error = 0;
    level.thermal_residual = thermal.residual_dot2;
    for (std::size_t cv = 0; cv < thermal.T_cell.size(); ++cv) {
        require(std::isfinite(thermal.T_cell[cv]), "finite CV temperature");
        level.cell_temperature_error =
            std::max(level.cell_temperature_error,
                     std::abs(thermal.T_cell[cv] - (300 + gz * grid.cv_centroid[cv][2])));
    }
    gates.check(level.cell_temperature_error <= 1e-11, "FVM max cell temperature error <= 1e-11");
    const auto start = Clock::now();
    auto solved = pf::solve(grid, thermal, problem);
    level.seconds = std::chrono::duration<double>(Clock::now() - start).count();
    const auto result = take(std::move(solved), "product free-surface thermal warpage solve");
    level.dofs = result.displacement.size();
    level.free_dofs = result.free_dofs;
    level.iterations = result.iterations;
    level.residual = result.residual_norm;
    level.rhs = result.rhs_norm;
    level.slave_checked = result.slave_essential_checked;
    level.slave_deviation = result.max_slave_essential_deviation;
    require(!result.temperature.empty() &&
                result.temperature.size() == result.temperature_points.size() &&
                result.temperature_delta.size() == result.temperature.size(),
            "nonempty matching temperature, point, and rise arrays");
    level.point_temperature_error = 0;
    level.rise_error = 0;
    for (std::size_t q = 0; q < result.temperature.size(); ++q) {
        const auto z = result.temperature_points[q].position[2];
        require(std::isfinite(z) && std::isfinite(result.temperature[q]) &&
                    std::isfinite(result.temperature_delta[q]),
                "finite mapped temperature and rise");
        level.point_temperature_error = std::max(level.point_temperature_error,
                                                 std::abs(result.temperature[q] - (300 + gz * z)));
        level.rise_error =
            std::max(level.rise_error, std::abs(result.temperature_delta[q] - gz * z));
    }
    gates.check(level.point_temperature_error <= 1e-10, "absolute temperature mapping <= 1e-10");
    gates.check(level.rise_error <= 1e-10, "nonzero-reference temperature rise mapping <= 1e-10");
    gates.check(std::isfinite(result.residual_norm) && std::isfinite(result.rhs_norm) &&
                    result.rhs_norm > 0 && result.residual_norm <= 1e-10 * result.rhs_norm,
                "R5 finite true residual <= 1e-10 * positive rhs norm");
    gates.check(result.reason > 0 && !result.zero_rhs && result.pc_used == "boomeramg",
                "positive KSP reason, nonzero RHS, explicit boomeramg used");
    gates.check(result.slave_essential_checked > 0,
                "bottom quadratic boundary exercises essential slave interpolation");
    if (level.n == 16)
        gates.check(level.dofs <= 200000, "N=16 total displacement DOFs <= 200000");
    level.errors = integrate_errors(grid, problem, result);
    for (double error : {level.errors->u, level.errors->sigma, level.errors->vem})
        gates.check(std::isfinite(error) && error > 1e-14, "each error finite and > 1e-14");
    gates.finish();
}

double slope(const std::array<Level, 3>& levels, const std::array<double, 3>& errors) {
    double mean_h = 0, mean_e = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        require(std::isfinite(errors[i]) && errors[i] > 1e-14,
                "positive finite errors before log fit");
        mean_h += std::log(levels[i].h) / 3;
        mean_e += std::log(errors[i]) / 3;
    }
    double numerator = 0, denominator = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        const double dh = std::log(levels[i].h) - mean_h;
        numerator += dh * (std::log(errors[i]) - mean_e);
        denominator += dh * dh;
    }
    require(denominator > 0, "nondegenerate log-h regression");
    return numerator / denominator;
}
void convergence(const std::array<Level, 3>& levels) {
    Gates gates;
    for (std::size_t i = 1; i < levels.size(); ++i)
        gates.check(levels[i].prisms > levels[i - 1].prisms, "Prism1 counts strictly increase");
    for (const auto& level : levels)
        require(level.errors.has_value(), "convergence unavailable: a level prerequisite failed");
    const std::array<double, 3> u{levels[0].errors->u, levels[1].errors->u, levels[2].errors->u};
    const std::array<double, 3> s{
        levels[0].errors->sigma, levels[1].errors->sigma, levels[2].errors->sigma};
    const std::array<double, 3> v{
        levels[0].errors->vem, levels[1].errors->vem, levels[2].errors->vem};
    for (std::size_t i = 1; i < 3; ++i) {
        gates.check(u[i - 1] > u[i], "displacement errors strictly decrease");
        gates.check(s[i - 1] > s[i], "total stress errors strictly decrease");
        gates.check(v[i - 1] > v[i], "VEM-only stress errors strictly decrease");
    }
    const double pu = slope(levels, u), ps = slope(levels, s), pv = slope(levels, v);
    std::cout << "slopes p_u=" << pu << " p_sigma=" << ps << " p_sigma_VEM=" << pv << '\n';
    gates.check(std::isfinite(pu) && pu >= 1.7, "p_u >= 1.7");
    gates.check(std::isfinite(ps) && ps >= .7, "p_sigma >= 0.7");
    gates.check(std::isfinite(pv) && pv >= .7, "p_sigma_VEM >= 0.7");
    gates.finish();
}
void resources(Clock::time_point start) {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage(RUSAGE_SELF)");
#if defined(__APPLE__)
    const double rss_mib = static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#elif defined(__linux__)
    const double rss_mib = static_cast<double>(usage.ru_maxrss) / 1024;
#else
#error "Define peak RSS units for this platform before running the resource gate"
#endif
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    std::cout << "resources wall_seconds=" << elapsed << " peak_rss_MiB=" << rss_mib << '\n';
    Gates gates;
    gates.check(elapsed <= 240, "whole-test wall time <= 240 seconds");
    gates.check(rss_mib <= 2048, "peak RSS <= 2048 MiB");
    gates.finish();
}
} // namespace

int main(int argc, char** argv) {
    const auto start = Clock::now();
    PetscSession petsc(argc, argv);
    Suite suite;
    std::cout << std::setprecision(17);
    suite.run("analytic stress and independent gradient oracles", oracle_self_checks);
    const bool oracles_valid = suite.failed == 0;
    std::array<Level, 3> levels{};
    const std::array<int, 3> sizes{4, 8, 16};
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        levels[i].n = sizes[i];
        levels[i].h = 1.0 / sizes[i];
        suite.run("cut thermal warpage N=" + std::to_string(sizes[i]), [&] {
            require(oracles_valid, "numerical oracle prerequisite failed");
            solve_level(levels[i]);
        });
        levels[i].print();
    }
    suite.run("three-level monotonic convergence", [&] { convergence(levels); });
    suite.run("wall time and peak RSS", [&] { resources(start); });
    if (suite.failed) {
        std::cerr
            << "ESCALATE: fixed acceptance gates failed; retain thresholds and product code.\n";
        for (const auto& level : levels)
            level.print();
    }
    return suite.finish();
}
