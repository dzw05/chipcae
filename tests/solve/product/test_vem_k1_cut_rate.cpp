#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "chipcae/solvers/fvm/thermal.hpp"
#include "fvm_test_util.hpp"

#include <chrono>
#include <numbers>
#include <random>
#include <sys/resource.h>
#include <sys/time.h>

namespace {
using fvm_test::cube;
using fvm_test::PetscSession;
using fvm_test::require;
using fvm_test::Suite;
using fvm_test::take;
using fvm_test::vertex;
namespace fv = chipcae::solvers::fvm;
namespace pf = chipcae::solvers::fem::product;
using Point = pf::Point;
using XY = std::array<double, 2>;
using Polygon = std::vector<XY>;
using Tensor = std::array<Point, 3>; // [displacement/stress component][derivative direction]
using Clock = std::chrono::steady_clock;
constexpr double kYoung = 2, kPoisson = .3, kAlpha = .01, kRise = 3;
constexpr double kLambda = kYoung * kPoisson / ((1 + kPoisson) * (1 - 2 * kPoisson));
constexpr double kMu = kYoung / (2 * (1 + kPoisson));
constexpr double kPi = std::numbers::pi, kAmplitude = .1, kCoordinateDoor = 1e-12;
constexpr double kTransferDoor = 2e-11;

Point exact_displacement(const Point& x) {
    const auto sx = std::sin(kPi * x[0]), cx = std::cos(kPi * x[0]);
    const auto sy = std::sin(kPi * x[1]), cy = std::cos(kPi * x[1]);
    return {kAmplitude * sx * cy * (1 + x[2]),
            kAmplitude * cx * sy * x[2] * x[2],
            kAmplitude * std::sin(kPi * (x[0] + x[1])) * (1 - x[2])};
}
Tensor exact_gradient(const Point& x) {
    const auto sx = std::sin(kPi * x[0]), cx = std::cos(kPi * x[0]);
    const auto sy = std::sin(kPi * x[1]), cy = std::cos(kPi * x[1]);
    const auto s = std::sin(kPi * (x[0] + x[1])), c = std::cos(kPi * (x[0] + x[1]));
    const auto z = x[2], a = kAmplitude, q = kPi;
    return {{{a * q * cx * cy * (1 + z), -a * q * sx * sy * (1 + z), a * sx * cy},
             {-a * q * sx * sy * z * z, a * q * cx * cy * z * z, 2 * a * cx * sy * z},
             {a * q * c * (1 - z), a * q * c * (1 - z), -a * s}}};
}
Tensor stress(const Tensor& gradient) {
    Tensor value{};
    const auto trace = gradient[0][0] + gradient[1][1] + gradient[2][2];
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j) {
            value[i][j] = kMu * (gradient[i][j] + gradient[j][i]);
            if (i == j)
                value[i][j] += kLambda * trace - (3 * kLambda + 2 * kMu) * kAlpha * kRise;
        }
    return value;
}
Point body_force(const Point& x) {
    // Closed form of -mu*Delta(u) - (lambda+mu)*grad(div(u)).
    // The independently differentiated stress below also includes thermal stress.
    const auto sx = std::sin(kPi * x[0]), cx = std::cos(kPi * x[0]);
    const auto sy = std::sin(kPi * x[1]), cy = std::cos(kPi * x[1]);
    const auto s = std::sin(kPi * (x[0] + x[1])), c = std::cos(kPi * (x[0] + x[1]));
    const auto z = x[2], a = kAmplitude, q = kPi, A = 1 + z + z * z;
    return {
        a * (2 * kMu * q * q * sx * cy * (1 + z) + (kLambda + kMu) * (q * q * sx * cy * A + q * c)),
        a * (kMu * cx * sy * (2 * q * q * z * z - 2) +
             (kLambda + kMu) * (q * q * cx * sy * A + q * c)),
        a * (2 * kMu * q * q * s * (1 - z) - (kLambda + kMu) * q * cx * cy * (1 + 2 * z))};
}
void check_body_force() {
    std::mt19937 random(0x4b314355U);
    // One engine word per coordinate; no implementation-dependent real distribution.
    auto uniform = [&] { return (static_cast<double>(random()) + .5) / 4294967296.0; };
    double maximum_force = 0, maximum_error = 0;
    constexpr double delta = 1e-5;
    for (int sample = 0; sample < 50; ++sample) {
        // Strictly inside every retained domain (c >= .7).
        const Point x{.05 + .35 * uniform(), .05 + .4 * uniform(), .05 + .9 * uniform()};
        const auto f = body_force(x);
        Point fd{};
        for (std::size_t j = 0; j < 3; ++j) {
            auto plus = x, minus = x;
            plus[j] += delta;
            minus[j] -= delta;
            const auto sp = stress(exact_gradient(plus)), sm = stress(exact_gradient(minus));
            for (std::size_t i = 0; i < 3; ++i)
                fd[i] -= (sp[i][j] - sm[i][j]) / (2 * delta);
        }
        for (std::size_t i = 0; i < 3; ++i) {
            require(std::isfinite(f[i]) && std::isfinite(fd[i]), "finite body-force check");
            maximum_force = std::max(maximum_force, std::abs(f[i]));
            maximum_error = std::max(maximum_error, std::abs(fd[i] - f[i]));
        }
    }
    std::cout << "body-force max_error=" << maximum_error << " max_force=" << maximum_force
              << " relative=" << maximum_error / maximum_force << std::endl;
    require(std::isfinite(maximum_force) && maximum_force > 0, "nonzero force normalization");
    require(maximum_error <= 1e-6 * maximum_force, "independent stress-divergence body force");
}

double area(const Polygon& polygon) {
    if (polygon.size() < 3)
        return 0;
    // Translate before taking cross products to avoid cancellation for tiny footprints.
    double twice = 0;
    for (std::size_t i = 1; i + 1 < polygon.size(); ++i)
        twice += (polygon[i][0] - polygon[0][0]) * (polygon[i + 1][1] - polygon[0][1]) -
                 (polygon[i][1] - polygon[0][1]) * (polygon[i + 1][0] - polygon[0][0]);
    return twice / 2;
}
Polygon clip_square(double x0, double y0, double h, double c) {
    const Polygon square{{x0, y0}, {x0 + h, y0}, {x0 + h, y0 + h}, {x0, y0 + h}};
    Polygon clipped;
    for (std::size_t i = 0; i < square.size(); ++i) {
        const auto& a = square[i];
        const auto& b = square[(i + 1) % square.size()];
        const bool in_a = a[0] + .5 * a[1] <= c, in_b = b[0] + .5 * b[1] <= c;
        if (in_a)
            clipped.push_back(a);
        if (in_a != in_b) {
            // Canonical edge intersections, identical from either adjacent square.
            if (std::abs(a[1] - b[1]) <= kCoordinateDoor)
                clipped.push_back({c - .5 * a[1], a[1]});
            else
                clipped.push_back({a[0], 2 * (c - a[0])});
        }
    }
    return clipped;
}
struct Footprint {
    Polygon polygon;
    bool full{};
    double eta{};
};
struct Geometry {
    int n{}, candidate{};
    double h{}, c{}, min_eta = 1, max_eta = 0, volume{};
    std::size_t prisms{}, hexes{}, small{};
    std::array<std::size_t, 4> eta_bins{}; // [.01,.05), [.05,.25), [.25,.5), [.5,1]
    std::vector<Footprint> footprints;
    std::vector<pf::Cell> cells;
};
Geometry select_geometry(int n) {
    const double h = 1.0 / n;
    for (int j = 0; j < 64; ++j) {
        const double c = .7 + j * h / 64;
        bool hits_vertex = false;
        for (int y = 0; y <= n; ++y)
            for (int x = 0; x <= n; ++x)
                hits_vertex |= std::abs(x * h + .5 * y * h - c) <= kCoordinateDoor;
        if (hits_vertex)
            continue;
        Geometry geometry;
        geometry.n = n;
        geometry.candidate = j;
        geometry.h = h;
        geometry.c = c;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                auto polygon = clip_square(x * h, y * h, h, c);
                const bool full = (x + 1) * h + .5 * (y + 1) * h < c;
                const auto eta = area(polygon) / (h * h);
                if (!polygon.empty()) {
                    require(eta > 0, "CCW positive clipped area");
                    if (!full) {
                        geometry.min_eta = std::min(geometry.min_eta, eta);
                        geometry.max_eta = std::max(geometry.max_eta, eta);
                    }
                }
                geometry.footprints.push_back({std::move(polygon), full, eta});
            }
        if (geometry.min_eta >= .01 && geometry.min_eta <= .05 && geometry.max_eta > 0)
            return geometry;
    }
    throw std::runtime_error("ESCALATE: no candidate satisfies the brief's eta interval");
}
fv::FvGrid cut_grid(const Geometry& geometry, const fvm_test::mesh::HexMeshArrays& arrays) {
    namespace cut = fvm_test::mesh::cut;
    cut::CutGeometry domain;
    domain.planes = {{0, {1, .5, 0}, geometry.c}};
    cut::CutOptions options;
    options.quad_degree = 2;
    options.small_sub_vf = 0; // Retain every selected prism; do not merge the near-1% cells.
    // The const overload preserves background parent indices and GIDs. Both solvers
    // use the retained CVs, as required by the M3 thermal-grid correction.
    const auto layer = take(cut::build_cut_layer(arrays, domain, options), "retained cut layer");
    return take(fv::build_grid(arrays, &layer), "retained cut FV grid");
}
void populate_cells(Geometry& g,
                    const fvm_test::mesh::HexMeshArrays& arrays,
                    const fv::FvGrid& grid) {
    std::set<std::size_t> source_cvs;
    for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
        const auto e = static_cast<std::size_t>(grid.cv_elem[cv]);
        const auto lo = vertex(arrays, e, 0), hi = vertex(arrays, e, 6);
        const auto ix = static_cast<std::size_t>(std::llround(lo[0] / g.h));
        const auto iy = static_cast<std::size_t>(std::llround(lo[1] / g.h));
        const auto& footprint = g.footprints.at(ix + static_cast<std::size_t>(g.n) * iy);
        if (footprint.polygon.empty())
            continue;
        pf::Cell cell;
        cell.kind = footprint.full ? pf::Kind::Hex27 : pf::Kind::Prism1;
        cell.footprint = footprint.polygon; // cached XY data reused in every z layer
        cell.source_cv = cv;
        cell.parent_elem_gid = arrays.elem_gid.at(e);
        cell.z0 = lo[2];
        cell.z1 = hi[2];
        cell.eta = footprint.eta;
        cell.material = {kYoung, kPoisson, kAlpha};
        require(source_cvs.insert(cv).second, "unique original source CV");
        require(area(cell.footprint) > 0 && cell.z1 > cell.z0, "positive CCW cell volume");
        require(cell.eta >= .01, "eta >= 0.01 including equality");
        const auto volume = area(cell.footprint) * (cell.z1 - cell.z0);
        require(std::abs(grid.cv_volume[cv] - volume) <= 1e-12 * volume,
                "thermal CV volume matches independently clipped mechanical cell");
        g.volume += volume;
        if (footprint.full)
            ++g.hexes;
        else {
            ++g.prisms;
            g.small += cell.eta < .05 ? 1 : 0;
            const std::size_t bin = cell.eta < .05 ? 0 : cell.eta < .25 ? 1 : cell.eta < .5 ? 2 : 3;
            ++g.eta_bins[bin];
        }
        g.cells.push_back(std::move(cell));
    }
    std::cout << "geometry N=" << g.n << " h=" << g.h << " j=" << g.candidate << " c=" << g.c
              << " Hex27=" << g.hexes << " Prism1=" << g.prisms << " eta_min=" << g.min_eta
              << " eta_max=" << g.max_eta << " eta_bins=[" << g.eta_bins[0] << ',' << g.eta_bins[1]
              << ',' << g.eta_bins[2] << ',' << g.eta_bins[3] << "] volume=" << g.volume
              << " volume_error=" << g.volume - (g.c - .25) << std::endl;
    require(g.prisms > 0 && g.hexes > 0 && g.small > 0, "mixed mesh including eta < .05");
    require(g.cells.size() == grid.cv_volume.size(), "one mechanical cell per retained thermal CV");
    require(g.min_eta >= .01 && g.min_eta <= .05, "minimum eta in [.01,.05]");
    require(std::abs(g.volume - (g.c - .25)) <= 1e-12 * std::abs(g.c - .25),
            "analytic retained volume");
}

struct Bounds {
    Point lo, hi;
};
Bounds bounds(const pf::Cell& cell) {
    Bounds b{{cell.footprint[0][0], cell.footprint[0][1], cell.z0},
             {cell.footprint[0][0], cell.footprint[0][1], cell.z1}};
    for (const auto& p : cell.footprint)
        for (std::size_t d = 0; d < 2; ++d) {
            b.lo[d] = std::min(b.lo[d], p[d]);
            b.hi[d] = std::max(b.hi[d], p[d]);
        }
    return b;
}
std::array<std::size_t, 27>
hex_nodes(const pf::Cell& cell, const pf::Result& result, const std::vector<std::size_t>& ids) {
    require(ids.size() == 27, "27 Hex27 point nodes");
    std::array<std::size_t, 27> ordered{};
    std::array<bool, 27> seen{};
    const auto b = bounds(cell);
    for (auto id : ids) {
        require(id < result.nodes.size(), "Hex27 node index in range");
        std::array<std::size_t, 3> tuple{};
        for (std::size_t d = 0; d < 3; ++d) {
            const auto t = (result.nodes[id][d] - b.lo[d]) / (b.hi[d] - b.lo[d]);
            const auto index = std::lround(2 * t);
            require(index >= 0 && index <= 2 && std::abs(t - .5 * index) <= 1e-12,
                    "Hex27 normalized coordinates in {0,1/2,1}");
            tuple[d] = static_cast<std::size_t>(index);
        }
        const auto slot = tuple[0] + 3 * tuple[1] + 9 * tuple[2];
        require(!seen[slot], "unique Hex27 tensor tuple");
        seen[slot] = true;
        ordered[slot] = id;
    }
    require(std::all_of(seen.begin(), seen.end(), [](bool v) { return v; }),
            "every Hex27 tensor tuple occurs once");
    return ordered;
}
void prism_nodes(const pf::Cell& cell,
                 const pf::Result& result,
                 const std::vector<std::size_t>& ids) {
    const auto count = cell.footprint.size();
    require(ids.size() == 2 * count, "Prism1 has 2n vertex point values");
    std::vector<bool> seen(2 * count);
    for (auto id : ids) {
        require(id < result.nodes.size(), "Prism1 node index in range");
        const auto& x = result.nodes[id];
        std::size_t matches = 0;
        for (std::size_t k = 0; k < 2; ++k)
            for (std::size_t v = 0; v < count; ++v)
                if (std::abs(x[0] - cell.footprint[v][0]) <= kCoordinateDoor &&
                    std::abs(x[1] - cell.footprint[v][1]) <= kCoordinateDoor &&
                    std::abs(x[2] - (k ? cell.z1 : cell.z0)) <= kCoordinateDoor) {
                    require(!seen[k * count + v], "unique Prism1 vertex");
                    seen[k * count + v] = true;
                    ++matches;
                }
        require(matches == 1, "Prism1 point matches exactly one geometric vertex");
    }
}
std::array<double, 3> lagrange(double t) {
    return {2 * (t - .5) * (t - 1), 4 * t * (1 - t), 2 * t * (t - .5)};
}
std::array<double, 3> lagrange_derivative(double t) {
    return {4 * t - 3, 4 - 8 * t, 4 * t - 1};
}
Tensor hex_gradient(const Bounds& b,
                    const std::array<std::size_t, 27>& nodes,
                    const pf::Result& result,
                    const Point& x) {
    std::array<Point, 3> values{}, derivatives{};
    for (std::size_t d = 0; d < 3; ++d) {
        const auto length = b.hi[d] - b.lo[d];
        const auto t = (x[d] - b.lo[d]) / length;
        values[d] = lagrange(t);
        derivatives[d] = lagrange_derivative(t);
        for (auto& derivative : derivatives[d])
            derivative /= length;
    }
    Tensor gradient{};
    for (std::size_t k = 0; k < 3; ++k)
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t i = 0; i < 3; ++i) {
                const auto id = nodes[i + 3 * j + 9 * k];
                const Point basis{derivatives[0][i] * values[1][j] * values[2][k],
                                  values[0][i] * derivatives[1][j] * values[2][k],
                                  values[0][i] * values[1][j] * derivatives[2][k]};
                for (std::size_t component = 0; component < 3; ++component)
                    for (std::size_t d = 0; d < 3; ++d)
                        gradient[component][d] +=
                            result.displacement[3 * id + component] * basis[d];
            }
    return gradient;
}
Tensor affine_gradient(const pf::Result& result, const std::vector<std::size_t>& ids) {
    // Centered, separately scaled QR least squares; no normal equations on small cuts.
    const auto rows = ids.size();
    Point center{}, scale{};
    for (auto id : ids)
        for (std::size_t d = 0; d < 3; ++d)
            center[d] += result.nodes[id][d] / static_cast<double>(rows);
    for (auto id : ids)
        for (std::size_t d = 0; d < 3; ++d)
            scale[d] = std::max(scale[d], std::abs(result.nodes[id][d] - center[d]));
    for (auto s : scale)
        require(s > 0 && std::isfinite(s), "nondegenerate affine fit scale");
    std::array<std::vector<double>, 4> q;
    std::array<std::array<double, 4>, 4> r{};
    for (std::size_t col = 0; col < 4; ++col) {
        q[col].resize(rows);
        for (std::size_t row = 0; row < rows; ++row)
            q[col][row] =
                col == 0 ? 1 : (result.nodes[ids[row]][col - 1] - center[col - 1]) / scale[col - 1];
        // Two-pass modified Gram-Schmidt for nearly triangular sliver footprints.
        for (int pass = 0; pass < 2; ++pass)
            for (std::size_t prev = 0; prev < col; ++prev) {
                const auto projection =
                    std::inner_product(q[prev].begin(), q[prev].end(), q[col].begin(), 0.0);
                r[prev][col] += projection;
                for (std::size_t row = 0; row < rows; ++row)
                    q[col][row] -= projection * q[prev][row];
            }
        r[col][col] =
            std::sqrt(std::inner_product(q[col].begin(), q[col].end(), q[col].begin(), 0.0));
        require(std::isfinite(r[col][col]) && r[col][col] > 1e-12, "full-rank affine QR");
        for (auto& entry : q[col])
            entry /= r[col][col];
    }
    Tensor gradient{};
    for (std::size_t component = 0; component < 3; ++component) {
        std::array<double, 4> coefficient{};
        for (std::size_t col = 0; col < 4; ++col)
            for (std::size_t row = 0; row < rows; ++row)
                coefficient[col] += q[col][row] * result.displacement[3 * ids[row] + component];
        for (int col = 3; col >= 0; --col) {
            for (int next = col + 1; next < 4; ++next)
                coefficient[col] -= r[col][next] * coefficient[next];
            coefficient[col] /= r[col][col];
        }
        for (std::size_t d = 0; d < 3; ++d)
            gradient[component][d] = coefficient[d + 1] / scale[d];
    }
    return gradient;
}
struct QuadraturePoint {
    Point x;
    double weight{};
};
std::vector<QuadraturePoint> quadrature(const pf::Cell& cell) {
    const std::array<double, 3> gauss{
        .5 * (1 - std::sqrt(3.0 / 5)), .5, .5 * (1 + std::sqrt(3.0 / 5))};
    constexpr std::array<double, 3> weights{5.0 / 18, 4.0 / 9, 5.0 / 18};
    std::vector<QuadraturePoint> points;
    const auto dz = cell.z1 - cell.z0;
    if (cell.kind == pf::Kind::Hex27) {
        const auto b = bounds(cell);
        for (std::size_t k = 0; k < 3; ++k)
            for (std::size_t j = 0; j < 3; ++j)
                for (std::size_t i = 0; i < 3; ++i)
                    points.push_back({{b.lo[0] + (b.hi[0] - b.lo[0]) * gauss[i],
                                       b.lo[1] + (b.hi[1] - b.lo[1]) * gauss[j],
                                       cell.z0 + dz * gauss[k]},
                                      (b.hi[0] - b.lo[0]) * (b.hi[1] - b.lo[1]) * dz * weights[i] *
                                          weights[j] * weights[k]});
    } else {
        // Positive, degree-five seven-point triangle rule (weights normalized to area).
        constexpr std::array<Point, 7> barycentric{
            {{1.0 / 3, 1.0 / 3, 1.0 / 3},
             {.059715871789770, .470142064105115, .470142064105115},
             {.470142064105115, .059715871789770, .470142064105115},
             {.470142064105115, .470142064105115, .059715871789770},
             {.797426985353087, .1012865073234565, .1012865073234565},
             {.1012865073234565, .797426985353087, .1012865073234565},
             {.1012865073234565, .1012865073234565, .797426985353087}}};
        constexpr std::array<double, 7> triangle_weights{.225,
                                                         .132394152788506,
                                                         .132394152788506,
                                                         .132394152788506,
                                                         .125939180544827,
                                                         .125939180544827,
                                                         .125939180544827};
        for (std::size_t t = 1; t + 1 < cell.footprint.size(); ++t) {
            const Polygon triangle{cell.footprint[0], cell.footprint[t], cell.footprint[t + 1]};
            const auto triangle_area = area(triangle);
            require(triangle_area > 0, "positive convex triangle fan");
            for (std::size_t q = 0; q < barycentric.size(); ++q)
                for (std::size_t k = 0; k < 3; ++k) {
                    Point x{0, 0, cell.z0 + dz * gauss[k]};
                    for (std::size_t v = 0; v < 3; ++v)
                        for (std::size_t d = 0; d < 2; ++d)
                            x[d] += barycentric[q][v] * triangle[v][d];
                    points.push_back({x, triangle_area * dz * triangle_weights[q] * weights[k]});
                }
        }
    }
    double weight_sum = 0;
    for (const auto& q : points) {
        require(q.weight > 0 && std::isfinite(q.weight), "finite positive quadrature weight");
        weight_sum += q.weight;
    }
    const auto volume = area(cell.footprint) * dz;
    require(std::abs(weight_sum - volume) <= 1e-12 * volume, "quadrature integrates cell volume");
    return points;
}
double tensor_error_squared(const Tensor& a, const Tensor& b) {
    double error = 0;
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            error += (a[i][j] - b[i][j]) * (a[i][j] - b[i][j]);
    return error; // Full Frobenius norm: both symmetric off-diagonal entries count.
}
void check_recovery() {
    pf::Cell hex;
    hex.kind = pf::Kind::Hex27;
    hex.footprint = {{.2, .3}, {.6, .3}, {.6, .9}, {.2, .9}};
    hex.z0 = .1;
    hex.z1 = .8;
    pf::Result q2;
    std::vector<std::size_t> ids;
    // A permuted point order ensures tensor recovery uses coordinates, not solver numbering.
    for (int node = 26; node >= 0; --node) {
        const auto i = node % 3, j = (node / 3) % 3, k = node / 9;
        Point x{.2 + .2 * i, .3 + .3 * j, .1 + .35 * k};
        ids.push_back(q2.nodes.size());
        q2.nodes.push_back(x);
        q2.displacement.insert(q2.displacement.end(),
                               {x[0] * x[0] * x[1] * x[2],
                                x[0] * x[1] * x[1] + x[2] * x[2],
                                x[0] * x[1] * x[2] * x[2]});
    }
    const auto ordered = hex_nodes(hex, q2, ids);
    for (const auto& qp : quadrature(hex)) {
        const auto& x = qp.x;
        const Tensor want{{{2 * x[0] * x[1] * x[2], x[0] * x[0] * x[2], x[0] * x[0] * x[1]},
                           {x[1] * x[1], 2 * x[0] * x[1], 2 * x[2]},
                           {x[1] * x[2] * x[2], x[0] * x[2] * x[2], 2 * x[0] * x[1] * x[2]}}};
        require(tensor_error_squared(hex_gradient(bounds(hex), ordered, q2, x), want) < 1e-24,
                "independent tensor-Q2 gradient recovery");
    }
    pf::Cell prism;
    prism.kind = pf::Kind::Prism1;
    prism.footprint = {{.4, .5}, {.401, .5}, {.4, .52}};
    prism.z0 = .2;
    prism.z1 = .7;
    const Tensor want{{{.7, -.3, .2}, {.1, .9, -.6}, {-.2, .4, .8}}};
    pf::Result affine;
    ids.clear();
    for (double z : {prism.z1, prism.z0})
        for (const auto& xy : prism.footprint) {
            Point x{xy[0], xy[1], z};
            ids.push_back(affine.nodes.size());
            affine.nodes.push_back(x);
            for (std::size_t d = 0; d < 3; ++d)
                affine.displacement.push_back(
                    .13 * (d + 1) +
                    std::inner_product(want[d].begin(), want[d].end(), x.begin(), 0.0));
        }
    prism_nodes(prism, affine, ids);
    require(tensor_error_squared(affine_gradient(affine, ids), want) < 1e-23,
            "independent affine QR recovery on a small triangular prism");
    double moment_x = 0, moment_z2 = 0;
    for (const auto& q : quadrature(prism)) {
        moment_x += q.weight * q.x[0];
        moment_z2 += q.weight * q.x[2] * q.x[2];
    }
    const auto volume = .5 * .001 * .02 * .5;
    require(std::abs(moment_x / volume - (.4 + .001 / 3)) < 1e-12 &&
                std::abs(moment_z2 / volume - (.2 * .2 + .2 * .7 + .7 * .7) / 3) < 1e-12,
            "prism quadrature analytic first and second moments");
    const Tensor shear{{{0, 2, 0}, {2, 0, 0}, {0, 0, 0}}};
    require(std::abs(tensor_error_squared(shear, Tensor{}) - 8) < 1e-12,
            "Frobenius norm counts both off-diagonal entries");
    std::cout << "recovery checks: Q2, affine QR, prism moments, Frobenius PASS" << std::endl;
}

struct Errors {
    double displacement{}, stress{}, vem_stress{};
};
Errors recover_errors(const Geometry& geometry, const pf::Result& result) {
    require(result.displacement.size() == 3 * result.nodes.size(),
            "three point displacement DOFs per node");
    require(result.cell_nodes.size() == geometry.cells.size(), "cell-node map dimensions");
    for (const auto& point : result.nodes)
        for (auto x : point)
            require(std::isfinite(x), "finite result node coordinates");
    for (auto u : result.displacement)
        require(std::isfinite(u), "finite displacement result");
    Errors sum;
    for (std::size_t c = 0; c < geometry.cells.size(); ++c) {
        const auto& cell = geometry.cells[c];
        const auto& ids = result.cell_nodes[c];
        std::array<std::size_t, 27> ordered{};
        Tensor constant_stress{};
        if (cell.kind == pf::Kind::Hex27)
            ordered = hex_nodes(cell, result, ids);
        else {
            prism_nodes(cell, result, ids);
            constant_stress = stress(affine_gradient(result, ids));
        }
        double nodal_error = 0;
        for (auto id : ids) {
            const auto exact = exact_displacement(result.nodes[id]);
            for (std::size_t d = 0; d < 3; ++d) {
                const auto error = result.displacement[3 * id + d] - exact[d];
                nodal_error += error * error;
            }
        }
        sum.displacement += area(cell.footprint) * (cell.z1 - cell.z0) * nodal_error /
                            static_cast<double>(ids.size());
        const auto b = bounds(cell);
        for (const auto& q : quadrature(cell)) {
            const auto computed = cell.kind == pf::Kind::Hex27
                                      ? stress(hex_gradient(b, ordered, result, q.x))
                                      : constant_stress;
            const auto contribution =
                q.weight * tensor_error_squared(computed, stress(exact_gradient(q.x)));
            sum.stress += contribution;
            if (cell.kind == pf::Kind::Prism1)
                sum.vem_stress += contribution;
        }
    }
    return {std::sqrt(sum.displacement), std::sqrt(sum.stress), std::sqrt(sum.vem_stress)};
}
double peak_rss_mib() {
    struct rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage peak RSS");
#if defined(__APPLE__)
    return static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#elif defined(__linux__)
    return static_cast<double>(usage.ru_maxrss) / 1024;
#else
#error "Peak RSS conversion requires Apple bytes or Linux KiB"
#endif
}
double seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
void uniform_temperature(const std::vector<double>& temperatures, const std::string& context) {
    require(!temperatures.empty(), context + " is nonempty");
    double maximum_error = 0;
    for (auto t : temperatures) {
        require(std::isfinite(t), context + " is finite");
        maximum_error = std::max(maximum_error, std::abs(t - kRise));
    }
    std::cout << context << " samples=" << temperatures.size() << " max_error=" << maximum_error
              << std::endl;
    require(maximum_error <= kTransferDoor * (1 + std::abs(kRise)),
            context + " uniform T=3 within transfer absolute/relative tolerance");
}
fv::ThermalResult solve_heat(const fv::FvGrid& grid, const fvm_test::mesh::HexMeshArrays& arrays) {
    fv::ThermalProblem heat;
    heat.k.assign(grid.cv_volume.size(), {1, 1, 1});
    heat.q_vol.assign(grid.cv_volume.size(), 0);
    heat.T_ref = 0;
    // Resolve conduction more tightly than the M3 absolute cell-temperature gate.
    heat.rtol = 1e-13;
    for (std::size_t f = 0; f < grid.faces.size(); ++f)
        if (grid.faces[f].hi < 0 && grid.faces[f].side >= 0 && grid.faces[f].side < 6) {
            fv::ThermalBc bc{};
            bc.kind = fv::ThermalBc::Kind::Dirichlet;
            bc.target = "layer:solid";
            bc.T = kRise;
            bc.face = f;
            heat.bcs.push_back(bc);
        }
    // M3 correction: the oblique embedded faces (side 6) use default insulation.
    // With zero source and axial T=3, the unique exact solution remains uniform.
    auto thermal = take(fv::solve_thermal(grid, arrays, heat, chipcae::Communicator::world()),
                        "uniform retained-domain conduction");
    require(thermal.T_cell.size() == grid.cv_volume.size(), "one temperature per retained CV");
    require(thermal.T_face.size() == grid.faces.size(), "one temperature per retained grid face");
    uniform_temperature(thermal.T_cell, "thermal CVs");
    for (auto t : thermal.T_cell)
        require(std::abs(t - kRise) <= 1e-11, "retained thermal CV absolute T=3 error <= 1e-11");
    uniform_temperature(thermal.T_face, "thermal faces");
    return thermal;
}
double slope(const std::array<double, 3>& errors) {
    const std::array<double, 3> log_h{std::log(.25), std::log(.125), std::log(.0625)};
    const double mean_x = std::accumulate(log_h.begin(), log_h.end(), 0.0) / 3;
    double mean_y = 0;
    for (auto e : errors)
        mean_y += std::log(e) / 3;
    double numerator = 0, denominator = 0;
    for (std::size_t i = 0; i < errors.size(); ++i) {
        numerator += (log_h[i] - mean_x) * (std::log(errors[i]) - mean_y);
        denominator += (log_h[i] - mean_x) * (log_h[i] - mean_x);
    }
    return numerator / denominator;
}
void convergence(Clock::time_point start) {
    check_body_force();
    check_recovery();
    std::array<Errors, 3> errors{};
    std::array<bool, 3> recovered{};
    std::vector<std::string> failures;
    std::size_t previous_prisms = 0, successful = 0, level = 0;
    for (int n : {4, 8, 16}) {
        try {
            auto geometry = select_geometry(n);
            const auto arrays = cube(n);
            const auto grid = cut_grid(geometry, arrays);
            populate_cells(geometry, arrays, grid);
            require(geometry.prisms > previous_prisms, "strict increase of Prism1 counts");
            previous_prisms = geometry.prisms;
            const auto thermal = solve_heat(grid, arrays);
            pf::Problem problem;
            problem.cells = geometry.cells;
            problem.heat_capacity.assign(grid.cv_volume.size(), 1);
            problem.reference_temperature = 0;
            problem.preconditioner = "boomeramg";
            problem.body = body_force;
            problem.essential = [c = geometry.c](const Point& x,
                                                 std::size_t d) -> std::optional<double> {
                bool boundary = std::abs(x[0] + .5 * x[1] - c) <= kCoordinateDoor;
                for (auto coordinate : x)
                    boundary |= std::abs(coordinate) <= kCoordinateDoor ||
                                std::abs(1 - coordinate) <= kCoordinateDoor;
                return boundary ? std::optional<double>(exact_displacement(x)[d]) : std::nullopt;
            };
            const auto product_start = Clock::now();
            auto outcome = pf::solve(grid, thermal, problem);
            const auto product_seconds = seconds(product_start);
            std::cout << "product N=" << n << " assembly_solve_s=" << product_seconds
                      << " peak_rss_MiB=" << peak_rss_mib() << std::endl;
            auto result = take(std::move(outcome), "product N=" + std::to_string(n));
            std::cout << "solver N=" << n << " total_dofs=" << result.displacement.size()
                      << " free_dofs=" << result.free_dofs << " iterations=" << result.iterations
                      << " reason=" << result.reason << " pc=" << result.pc_used
                      << " residual_norm=" << result.residual_norm
                      << " rhs_norm=" << result.rhs_norm
                      << " slave_essential_checked=" << result.slave_essential_checked
                      << " max_slave_deviation=" << result.max_slave_essential_deviation
                      << std::endl;
            uniform_temperature(result.temperature, "product quadrature temperature transfer");
            require(result.temperature.size() == result.temperature_points.size(),
                    "temperature transfer dimensions");
            // Check the rise used in assembly directly. Uniform thermal stress has zero
            // divergence, so displacement convergence alone could miss a dropped load.
            require(result.temperature_delta.size() == result.temperature_points.size(),
                    "temperature rise transfer dimensions");
            uniform_temperature(result.temperature_delta, "product quadrature temperature rise");
            errors[level] = recover_errors(geometry, result);
            recovered[level] = true;
            const auto& e = errors[level];
            std::cout << "errors N=" << n << " e_u=" << e.displacement << " e_sigma=" << e.stress
                      << " e_sigma_VEM=" << e.vem_stress << " elapsed_s=" << seconds(start)
                      << std::endl;
            require(result.displacement.size() <= 200000, "total displacement DOFs <= 200000");
            require(result.free_dofs > 0 && result.free_dofs <= result.displacement.size(),
                    "nonempty bounded free DOFs");
            require(result.slave_essential_checked > 0,
                    "prescribed boundary intersects the Hex27/Prism1 trace");
            require(std::isfinite(result.residual_norm) && result.residual_norm >= 0 &&
                        std::isfinite(result.rhs_norm) && result.rhs_norm > 0,
                    "finite residual and finite positive RHS norm");
            require(result.reason > 0 && result.pc_used == "boomeramg",
                    "positive KSP reason and explicit BoomerAMG");
            require(result.residual_norm <= 1e-10 * result.rhs_norm,
                    "R5 true relative residual <= 1e-10");
            for (auto value : {e.displacement, e.stress, e.vem_stress})
                require(std::isfinite(value) && value > 1e-14, "finite nonzero error > 1e-14");
            ++successful;
        } catch (const std::exception& error) {
            const auto failure = "N=" + std::to_string(n) + ": " + error.what();
            failures.push_back(failure);
            std::cerr << "ESCALATE " << failure << std::endl;
        }
        ++level;
    }
    const auto elapsed = seconds(start), rss = peak_rss_mib();
    std::cout << "whole_test_s=" << elapsed << " peak_rss_MiB=" << rss << std::endl;
    if (std::all_of(recovered.begin(), recovered.end(), [](bool ready) { return ready; })) {
        const std::array<double, 3> eu{
            errors[0].displacement, errors[1].displacement, errors[2].displacement};
        const std::array<double, 3> es{errors[0].stress, errors[1].stress, errors[2].stress};
        const std::array<double, 3> ev{
            errors[0].vem_stress, errors[1].vem_stress, errors[2].vem_stress};
        const auto pu = slope(eu), ps = slope(es), pv = slope(ev);
        std::cout << "slopes p_u=" << pu << " p_sigma=" << ps << " p_sigma_VEM=" << pv << std::endl;
        for (const auto& values : {eu, es, ev})
            require(values[0] > values[1] && values[1] > values[2],
                    "strict adjacent decrease for all three errors");
        require(std::isfinite(pu) && pu >= 1.7, "displacement slope >= 1.7");
        require(std::isfinite(ps) && ps >= .7, "global stress slope >= .7");
        require(std::isfinite(pv) && pv >= .7, "VEM stress slope >= .7");
    } else
        std::cout << "errors/slopes unavailable for rejected product solves" << std::endl;
    require(elapsed <= 240, "whole test wall time <= 240 s");
    require(rss <= 2048, "peak RSS <= 2048 MiB");
    std::ostringstream message;
    message << "ESCALATE: " << failures.size() << " failed levels";
    for (const auto& failure : failures)
        message << "\n" << failure;
    require(failures.empty() && successful == 3, message.str());
}
} // namespace
int main(int argc, char** argv) {
    const auto start = Clock::now();
    PetscSession petsc(argc, argv);
    std::cout << std::setprecision(17);
    Suite suite;
    suite.run("Hex27 + VEM k1 cut-prism manufactured convergence", [&] { convergence(start); });
    return suite.finish();
}
