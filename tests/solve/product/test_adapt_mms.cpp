#include "chipcae/adapt/m2_recut.hpp"
#include "chipcae/adapt/stop.hpp"
#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "fvm_test_util.hpp"

#include <iomanip>
#include <map>
#include <set>

using namespace fvm_test;
namespace ad = chipcae::adapt;
namespace bg = chipcae::adapt::private_adapter;
namespace pf = chipcae::solvers::fem::product;
namespace {
constexpr double kHeatDoor = .01, kWarpageDoor = .02, kTractionDoor = .05;
constexpr double kEqLower = 1, kEqUpper = 3, kDwrLower = .5, kDwrUpper = 2;
constexpr double kEquilibriumDoor = 1e-10, kTrendRoundoff = 2e-7, kArithmeticDoor = 2e-8;
constexpr double kYoung = 2, kAlpha = .01, kPoisson = 0, kThermalRtol = 1e-13;
constexpr double kRootTolerance = 1e-10, kMaximumOrder = 20, kOrderNeighborhood = .5;
// Isotropic refinement has N~h^-3. The theoretical goal order is two;
// GCI retains its conservative branch outside the declared neighborhood.
// Dörfler bulk parameter, fixed a priori (route ruling §4.1); theta<1 so the
// marked set is a strict, estimator-chosen subset of the x-slabs.
constexpr double kEffectiveOrder = 2, kMarkingTheta = .5;
// Background leaf budget, solver DOF budget, and the adaptive step cap: the
// loop stops ONLY when every §4.3 door passes; reaching the cap fails closed.
constexpr std::size_t kCellBudget = 4096, kDofBudget = 20000, kMaxLevels = 10;
// Shifted Legendre P3=20t^3-30t^2+12t-1. The enriched
// trace adjoint is projected to P2; its omitted mode is bounded below.
constexpr std::array<double, 4> kLegendreCubic{-1, 12, -30, 20};
constexpr double kNonunitEffectivityWitness = 1e-6;
constexpr std::array<double, 5> kX{
    .046910077030668, .230765344947158, .5, .769234655052842, .953089922969332};
constexpr std::array<double, 5> kW{
    .118463442528095, .239314335249683, .284444444444444, .239314335249683, .118463442528095};
double heat(double x) {
    return 1 + x - 2 * x * x * x + x * x * x * x;
}
double g(double x, double quadratic) {
    const auto s = x - .5;
    return s * s * s * s + quadratic * s * s;
}
double top(double x, double quadratic) {
    return g(x, quadratic) + kAlpha * heat(x);
}
// Independent formal integral of (1+x-2x^3+x^4)^2 on [0,1].
constexpr double traction_integral() {
    constexpr std::array<double, 5> coefficients{1, 1, 0, -2, 1};
    double integral = 0;
    for (std::size_t i = 0; i < coefficients.size(); ++i)
        for (std::size_t j = 0; j < coefficients.size(); ++j)
            integral += coefficients[i] * coefficients[j] / static_cast<double>(i + j + 1);
    return integral;
}
struct Trace {
    std::vector<double> x, u;
};
double heat_slope(double x) {
    return 1 - 6 * x * x + 4 * x * x * x;
}
double top_slope(double x, double quadratic) {
    const auto s = x - .5;
    return 4 * s * s * s + 2 * quadratic * s + kAlpha * heat_slope(x);
}
// Independent analytic energy-norm (flux L2) error of the trace's constant
// discrete flux, for the [1,3] energy-effectivity evidence (Zhiwei
// 2026-12-02 11:10). Five-point Gauss is exact for these integrands.
double energy_error(const Trace& t, bool mechanical, double quadratic) {
    double e2 = 0;
    for (std::size_t c = 0; c + 1 < t.x.size(); ++c) {
        const auto h = t.x[c + 1] - t.x[c], slope = (t.u[c + 1] - t.u[c]) / h;
        for (std::size_t q = 0; q < kX.size(); ++q) {
            const auto x = t.x[c] + h * kX[q];
            const auto d = (mechanical ? top_slope(x, quadratic) : heat_slope(x)) - slope;
            e2 += h * kW[q] * d * d;
        }
    }
    return std::sqrt(e2);
}
double at(const Trace& t, double x) {
    auto j = std::upper_bound(t.x.begin(), t.x.end(), x);
    const auto i = j == t.x.begin()
                       ? 0
                       : std::min(static_cast<std::size_t>(j - t.x.begin() - 1), t.x.size() - 2);
    const auto s = (x - t.x[i]) / (t.x[i + 1] - t.x[i]);
    return (1 - s) * t.u[i] + s * t.u[i + 1];
}
// Independent Gaussian elimination for the mixed adjoint B^T z=w. No solver
// implementation, archived numerical value or reference mesh supplies an oracle.
std::vector<double> adjoint(ad::Matrix a, std::vector<double> b) {
    for (std::size_t k = 0; k < b.size(); ++k) {
        auto pivot = k;
        for (std::size_t i = k + 1; i < b.size(); ++i)
            if (std::abs(a(i, k)) > std::abs(a(pivot, k)))
                pivot = i;
        require(std::abs(a(pivot, k)) > kEquilibriumDoor, "mixed adjoint rank");
        for (std::size_t j = k; j < b.size(); ++j)
            std::swap(a(k, j), a(pivot, j));
        std::swap(b[k], b[pivot]);
        for (std::size_t i = k + 1; i < b.size(); ++i) {
            const auto factor = a(i, k) / a(k, k);
            for (std::size_t j = k; j < b.size(); ++j)
                a(i, j) -= factor * a(k, j);
            b[i] -= factor * b[k];
        }
    }
    std::vector<double> z(b.size());
    for (std::size_t i = b.size(); i-- > 0;) {
        auto sum = b[i];
        for (std::size_t j = i + 1; j < b.size(); ++j)
            sum -= a(i, j) * z[j];
        z[i] = sum / a(i, i);
    }
    return z;
}
ad::EquilibrationSystem system(const Trace& t, bool mechanical, double quadratic) {
    const std::size_t n = t.x.size() - 1, degree = 3, width = degree + 1, size = n * width;
    ad::EquilibrationSystem s{ad::Matrix(size, size),
                              ad::Matrix(size, size),
                              std::vector<double>(size),
                              std::vector<double>(size),
                              kEquilibriumDoor,
                              0};
    std::size_t row = 0;
    for (std::size_t c = 0; c < n; ++c) {
        const auto x = t.x[c], h = t.x[c + 1] - x;
        s.discrete[c * width] = (mechanical ? 1 : -1) * (t.u[c + 1] - t.u[c]) / h;
        for (std::size_t i = 0; i < width; ++i)
            for (std::size_t j = 0; j < width; ++j)
                s.metric(c * width + i, c * width + j) = h / static_cast<double>(i + j + 1);
        // Differentiate q: heat -T''=12x(1-x); mechanics u_top'' is the known
        // manufactured load, including the thermal eigenstrain contribution.
        const std::array<double, 3> forcing =
            mechanical ? std::array<double, 3>{12 * (1 + kAlpha) * x * x - 12 * (1 + kAlpha) * x +
                                                   3 + 2 * quadratic,
                                               (24 * (1 + kAlpha) * x - 12 * (1 + kAlpha)) * h,
                                               12 * (1 + kAlpha) * h * h}
                       : std::array<double, 3>{12 * x - 12 * x * x, (12 - 24 * x) * h, -12 * h * h};
        for (std::size_t i = 0; i < degree; ++i) {
            s.constraints(row, c * width + i + 1) = static_cast<double>(i + 1) / h;
            s.loads[row++] = forcing[i];
        }
    }
    for (std::size_t c = 1; c < n; ++c) {
        for (std::size_t i = 0; i < width; ++i)
            s.constraints(row, (c - 1) * width + i) = 1;
        s.constraints(row, c * width) = -1;
        ++row;
    }
    for (std::size_t c = 0; c < n; ++c)
        for (std::size_t i = 0; i < width; ++i)
            s.constraints(row, c * width + i) = (t.x[c + 1] - t.x[c]) / static_cast<double>(i + 1);
    s.loads[row] = (mechanical ? 1 : -1) * (t.u.back() - t.u.front());
    return s;
}
std::vector<double> primitive_weights(const Trace& t, std::size_t degree, double x, double sign) {
    std::vector<double> w((t.x.size() - 1) * (degree + 1));
    for (std::size_t c = 0; c + 1 < t.x.size(); ++c) {
        const auto h = t.x[c + 1] - t.x[c], s = std::clamp((x - t.x[c]) / h, 0.0, 1.0);
        for (std::size_t j = 0; j <= degree; ++j)
            w[c * (degree + 1) + j] =
                sign * h * std::pow(s, static_cast<double>(j + 1)) / static_cast<double>(j + 1);
    }
    return w;
}
struct Estimate {
    double q, error, eq, dwr;
    std::vector<double> indicators;
};
Estimate estimate(const ad::EquilibrationSystem& s,
                  const ad::Reconstruction& r,
                  const std::vector<double>& w,
                  double offset,
                  double remainder,
                  double q,
                  double reference,
                  std::span<const double> eq_weights = {},
                  double eq_remainder = 0) {
    ad::Matrix transpose(s.constraints.cols, s.constraints.rows);
    for (std::size_t i = 0; i < transpose.rows; ++i)
        for (std::size_t j = 0; j < transpose.cols; ++j)
            transpose(i, j) = s.constraints(j, i);
    auto z = adjoint(transpose, w), residual = s.loads;
    for (std::size_t i = 0; i < residual.size(); ++i)
        for (std::size_t j = 0; j < s.discrete.size(); ++j)
            residual[i] -= s.constraints(i, j) * s.discrete[j];
    const auto dual = ad::dwr(residual, z, offset, remainder);
    const auto eq =
        ad::equilibrated_goal(s,
                              r,
                              eq_weights.empty() ? std::span<const double>(w) : eq_weights,
                              0,
                              offset,
                              remainder + eq_remainder);
    require(bool(dual) && bool(eq), "both independently assembled estimator families required");
    const auto error = std::abs(q - reference);
    require(std::isfinite(error) && error > 0, "independent nonzero manufactured goal error");
    return {q, error, eq.value->eta, dual.value->eta, dual.value->indicators};
}
void run(pf::Kind kind, double quadratic, bool require_convergence) {
    bg::CutModel cut;
    const auto seed_mesh = boxes({uniform(4), uniform(2), uniform(1)});
    auto root = bg::Background::from_tensor_grid(seed_mesh, cut, kCellBudget);
    require(bool(root), "M2 tensor-grid seed and fresh recut");
    auto background = std::move(*root.value);
    ad::StopInput stop;
    stop.characteristic = {2, 1, 1, 1, 0, kYoung, 1};
    stop.tol_rel = {kHeatDoor, kWarpageDoor, kTractionDoor};
    stop.effectivity_policy = {
        kEqLower, kEqUpper, kDwrLower, kDwrUpper, kTrendRoundoff, std::nullopt, std::nullopt};
    stop.gci_policy.fill({kEffectiveOrder, kOrderNeighborhood, kRootTolerance, kMaximumOrder});
    for (auto& e : stop.effectivity)
        e.origin = ad::ReferenceOrigin::Manufactured;
    bool nonunit = false;
    ad::StopReport report;
    for (std::size_t level = 0; level < kMaxLevels; ++level) {
        // The solve mesh takes its x-partition from the adapted M2 leaves.
        // Marked slabs are refined whole, so every leaf spans exactly one x
        // interval (checked below); the manufactured fields are y/z invariant
        // (checked below), so the transverse resolution stays at the seed.
        // Hanging-face mechanics is an M2 API gap; this keeps the solve conforming.
        std::set<double> breaks;
        for (const auto& leaf : background.leaves()) {
            breaks.insert(leaf.box.lower[0]);
            breaks.insert(leaf.box.upper[0]);
        }
        const std::vector<double> axis(breaks.begin(), breaks.end());
        for (const auto& leaf : background.leaves()) {
            const auto lo = std::lower_bound(axis.begin(), axis.end(), leaf.box.lower[0]);
            require(lo != axis.end() && lo + 1 != axis.end() && *(lo + 1) == leaf.box.upper[0],
                    "every adapted leaf spans exactly one solve x-interval");
        }
        auto arrays = boxes({axis, uniform(2), uniform(1)});
        // Two manufactured materials with equal coefficients: a transparent
        // interface with analytic traction. The actual expansion contrast is
        // zero, so scales use the measured nonzero QoIs, not an invented delta_alpha.
        arrays.attr_table.entries.push_back({"solid", "", 2, 2});
        arrays.attr_table.materials.emplace("transparent", 2);
        arrays.attr_table.bodies.emplace("transparent", 2);
        for (std::size_t e = 0; e < arrays.elem_gid.size(); ++e)
            if (vertex(arrays, e, 0)[1] >= .5)
                arrays.attribute[e] = 2;
        for (const auto& leaf : background.leaves())
            require(bool(leaf.geometry), "fresh production recut for every adapted leaf");
        auto grid = take(fv::build_grid(arrays), "production thermal grid");
        fv::ThermalProblem hp;
        hp.k.assign(grid.cv_volume.size(), {1, 1, 1});
        // Exact cell average of 12x(1-x) on the cell's OWN (nonuniform) width.
        std::map<double, double> cell_width;
        for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
            const auto e = static_cast<std::size_t>(grid.cv_elem[cv]);
            const auto h = vertex(arrays, e, 6)[0] - vertex(arrays, e, 0)[0];
            const auto x = grid.cv_centroid[cv][0];
            hp.q_vol.push_back(12 * x * (1 - x) - h * h);
            cell_width[x] = h;
        }
        hp.T_ref = 0;
        hp.rtol = kThermalRtol;
        for (std::size_t f = 0; f < grid.faces.size(); ++f)
            if (grid.faces[f].hi < 0) {
                const auto& face = grid.faces[f];
                fv::ThermalBc bc{};
                bc.kind = fv::ThermalBc::Kind::Flux;
                bc.target = "layer:solid";
                bc.face = f;
                if (face.axis == 0) {
                    bc.kind = fv::ThermalBc::Kind::Dirichlet;
                    bc.T = 1;
                }
                hp.bcs.push_back(bc);
            }
        auto thermal = take(fv::solve_thermal(grid, arrays, hp, chipcae::Communicator::world()),
                            "production heat solve");
        pf::Problem p;
        p.preconditioner = "gamg";
        p.heat_capacity.assign(grid.cv_volume.size(), 1);
        for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
            const auto e = static_cast<std::size_t>(grid.cv_elem[cv]);
            const auto lo = vertex(arrays, e, 0), hi = vertex(arrays, e, 6);
            pf::Cell c;
            c.kind = lo[0] >= .25 && hi[0] <= .75 ? pf::Kind::Hex27 : kind;
            c.source_cv = cv;
            c.material = {kYoung, kPoisson, kAlpha};
            c.footprint = {{lo[0], lo[1]}, {hi[0], lo[1]}, {hi[0], hi[1]}, {lo[0], hi[1]}};
            c.z0 = lo[2];
            c.z1 = hi[2];
            c.eta = 1;
            p.cells.push_back(c);
        }
        p.essential = [quadratic](const pf::Point& x, std::size_t d) -> std::optional<double> {
            if (d < 2)
                return 0;
            if (x[0] == 0 || x[0] == 1)
                return g(x[0], quadratic) + kAlpha * x[2] * heat(x[0]);
            return std::nullopt;
        };
        // In the enforced ux=uy=0 subspace, mu=1 and lambda=0:
        // -div sigma_z = -g''(x)-alpha*z*T''(x). The thermal load is
        // assembled from the SOLVED transferred temperatures, not this oracle.
        p.body = [quadratic](const pf::Point& x) -> pf::Point {
            return {0,
                    0,
                    -(12 * x[0] * x[0] - 12 * x[0] + 3 + 2 * quadratic) +
                        12 * kAlpha * x[2] * x[0] * (1 - x[0])};
        };
        auto u = take(pf::solve(grid, thermal, p), "production coupled mechanics");
        require(u.displacement.size() < kDofBudget, "closed-loop box DOF budget");
        // Fit the NUMERICAL plane. Non-affine k=1 errors can break the
        // analytic reflection symmetry; assuming a zero fitted slope would
        // silently change the frozen warpage observable.
        std::set<std::size_t> real_nodes;
        for (std::size_t c = 0; c < p.cells.size(); ++c) {
            const auto count = p.cells[c].kind == pf::Kind::Prism2 ? 5 * p.cells[c].footprint.size()
                                                                   : u.cell_nodes[c].size();
            for (std::size_t j = 0; j < count; ++j)
                real_nodes.insert(u.cell_nodes[c][j]);
        }
        std::map<double, std::map<double, double>> columns;
        for (auto i : real_nodes)
            if (u.nodes[i][2] == 1)
                columns[u.nodes[i][0]][u.nodes[i][1]] = u.displacement[3 * i + 2];
        // RULING B (Zhiwei 2026-12-02 11:10, adopted): the plane is the least-squares fit
        // weighted by top-face quadrature area. Each cell's top face gets its
        // own nodal rule: in x composite Simpson when the cell has a top
        // midpoint column (Q2 / k=2), else trapezoid (k=1 prism); in y the
        // column's own composite trapezoid. Weights sum to the unit top area.
        std::map<std::size_t, double> node_weight;
        for (std::size_t c = 0; c < p.cells.size(); ++c) {
            const auto count = p.cells[c].kind == pf::Kind::Prism2 ? 5 * p.cells[c].footprint.size()
                                                                   : u.cell_nodes[c].size();
            std::map<double, std::map<double, std::size_t>> face;
            for (std::size_t j = 0; j < count; ++j) {
                const auto i = u.cell_nodes[c][j];
                if (u.nodes[i][2] == 1)
                    face[u.nodes[i][0]][u.nodes[i][1]] = i;
            }
            if (face.empty())
                continue;
            require(face.size() == 2 || face.size() == 3, "top face has 2 or 3 x columns");
            const auto h = face.rbegin()->first - face.begin()->first;
            std::size_t k = 0;
            for (const auto& [x, ys] : face) {
                const double wx = face.size() == 3 ? (k == 1 ? 4 * h / 6 : h / 6) : h / 2;
                ++k;
                require(ys.size() >= 2, "top column spans the cell in y");
                for (auto it = ys.begin(); it != ys.end(); ++it) {
                    double wy = 0;
                    if (it != ys.begin())
                        wy += .5 * (it->first - std::prev(it)->first);
                    if (std::next(it) != ys.end())
                        wy += .5 * (std::next(it)->first - it->first);
                    node_weight[it->second] += wx * wy;
                }
            }
        }
        ad::Matrix plane_matrix(3, 3);
        std::vector<double> plane_rhs(3);
        double total_area = 0;
        for (auto [i, w] : node_weight) {
            const auto x = u.nodes[i][0], y = u.nodes[i][1], value = u.displacement[3 * i + 2];
            total_area += w;
            const std::array<double, 3> row{1, x, y};
            for (std::size_t a = 0; a < 3; ++a) {
                plane_rhs[a] += w * row[a] * value;
                for (std::size_t b = 0; b < 3; ++b)
                    plane_matrix(a, b) += w * row[a] * row[b];
            }
        }
        require(std::abs(total_area - 1) <= kArithmeticDoor,
                "top quadrature area is the unit face");
        const auto plane = adjoint(plane_matrix, plane_rhs);
        auto trace_at_y = [&](double y) {
            Trace trace;
            for (const auto& [x, values] : columns) {
                auto hi = values.lower_bound(y);
                double value;
                if (hi != values.end() && hi->first == y)
                    value = hi->second;
                else {
                    require(hi != values.begin() && hi != values.end(),
                            "top trace interpolation must stay inside the domain");
                    const auto lo = std::prev(hi);
                    const auto t = (y - lo->first) / (hi->first - lo->first);
                    value = (1 - t) * lo->second + t * hi->second;
                }
                trace.x.push_back(x);
                trace.u.push_back(value);
            }
            return trace;
        };
        double surface_min = INFINITY, surface_max = -INFINITY, min_x = 0, min_y = 0, max_x = 0,
               max_y = 0, min_raw = 0, max_raw = 0;
        auto sample = [&](double x, double y, double value) {
            const auto w = value - plane[0] - plane[1] * x - plane[2] * y;
            if (w < surface_min) {
                surface_min = w;
                min_x = x;
                min_y = y;
                min_raw = value;
            }
            if (w > surface_max) {
                surface_max = w;
                max_x = x;
                max_y = y;
                max_raw = value;
            }
        };
        for (const auto& [x, values] : columns)
            for (auto [y, value] : values)
                sample(x, y, value);
        require((max_x == 0 || max_x == 1) &&
                    std::abs(max_raw - top(max_x, quadratic)) <= kArithmeticDoor,
                "warpage maximum retains the prescribed endpoint trace");
        const auto mechanical = trace_at_y(min_y);
        const auto plane_offset = plane[1] * (max_x - min_x) + plane[2] * (max_y - min_y);
        Trace temperature{{0}, {1}};
        std::map<double, double> cell_t;
        for (std::size_t c = 0; c < grid.cv_volume.size(); ++c) {
            const auto x = grid.cv_centroid[c][0];
            auto [it, inserted] = cell_t.emplace(x, thermal.T_cell[c]);
            if (!inserted)
                require(std::abs(it->second - thermal.T_cell[c]) <= kArithmeticDoor,
                        "thermal invariant subspace is checked");
        }
        for (auto [x, v] : cell_t) {
            temperature.x.push_back(x);
            temperature.u.push_back(v);
        }
        temperature.x.push_back(1);
        temperature.u.push_back(1);
        const auto tmax = std::max_element(temperature.u.begin(), temperature.u.end());
        const auto a = temperature.x[static_cast<std::size_t>(tmax - temperature.u.begin())];
        auto hs = system(temperature, false, quadratic), ms = system(mechanical, true, quadratic);
        auto flux = ad::equilibrated_heat(hs), stress = ad::equilibrated_stress(ms);
        require(bool(flux) && bool(stress),
                "equilibrium reconstructions from load/continuity/Dirichlet mean");
        const auto root_minimum =
            quadratic >= 1.5 * kAlpha
                ? .5
                : .5 - std::sqrt((1.5 * kAlpha - quadratic) / (2 * (1 + kAlpha)));
        const auto minimum = min_x > .5 ? 1 - root_minimum : root_minimum;
        const auto tw = primitive_weights(temperature, 3, a, -1),
                   ww = primitive_weights(mechanical, 3, minimum, -1);
        auto enriched_weights = ww;
        double adjoint_remainder = 0;
        for (std::size_t c = 0; c + 1 < mechanical.x.size(); ++c) {
            double omitted = 0;
            for (std::size_t j = 0; j < 4; ++j)
                omitted += kLegendreCubic[j] * ww[4 * c + j];
            // P2 L2 projection annihilates the orthogonal cubic component.
            const auto defect = omitted / kLegendreCubic.back();
            enriched_weights[4 * c + 3] -= defect;
            // A certified triangle bound in this manufactured polynomial
            // equilibrium space, independent of the analytic QoI/true error.
            adjoint_remainder += std::abs(defect * stress.value->correction[4 * c + 3]);
        }
        const auto temp = estimate(hs, *flux.value, tw, heat(.5) - heat(a), 0, *tmax, heat(.5));
        const auto warp = estimate(ms,
                                   *stress.value,
                                   ww,
                                   min_raw - at(mechanical, minimum) + plane_offset,
                                   0,
                                   surface_max - surface_min,
                                   top(0, quadratic) - top(minimum, quadratic),
                                   enriched_weights,
                                   adjoint_remainder);
        // Here sigma_yy=-E*alpha*T because ux=uy=0 and nu=0.
        // The manufactured field is y,z invariant; the unit-volume integral
        // equals the unit-area material-interface traction integral.
        // Independent five-point quadrature integrates the analytic quartic
        // temperature squared exactly. Recover the transferred P1 field from
        // its moments, and check its manufactured y/z invariance explicitly.
        std::vector<double> slope(grid.cv_volume.size()), moment(slope.size());
        for (std::size_t q = 0; q < u.temperature.size(); ++q) {
            const auto& point = u.temperature_points[q];
            const auto dx = point.position[0] - grid.cv_centroid[point.cv][0];
            slope[point.cv] +=
                point.capacity_weight * dx * (u.temperature[q] - thermal.T_cell[point.cv]);
            moment[point.cv] += point.capacity_weight * dx * dx;
        }
        for (std::size_t cv = 0; cv < slope.size(); ++cv) {
            require(moment[cv] > 0, "positive transfer x moment");
            slope[cv] /= moment[cv];
        }
        for (std::size_t q = 0; q < u.temperature.size(); ++q) {
            const auto& point = u.temperature_points[q];
            require(std::abs(u.temperature[q] - thermal.T_cell[point.cv] -
                             slope[point.cv] * (point.position[0] -
                                                grid.cv_centroid[point.cv][0])) <= kArithmeticDoor,
                    "transferred manufactured field is y/z invariant");
        }
        std::map<double, std::pair<double, double>> trace_temperature;
        for (std::size_t cv = 0; cv < slope.size(); ++cv) {
            const auto x = grid.cv_centroid[cv][0];
            auto [it, added] =
                trace_temperature.emplace(x, std::pair{thermal.T_cell[cv], slope[cv]});
            if (!added)
                require(std::abs(it->second.first - thermal.T_cell[cv]) <= kArithmeticDoor &&
                            std::abs(it->second.second - slope[cv]) <= kArithmeticDoor,
                        "both sides of the transparent interface have the same trace");
        }
        auto reconstructed_temperature = [&](double x) {
            const auto w = primitive_weights(temperature, 3, x, -1);
            double value = 1;
            for (std::size_t j = 0; j < w.size(); ++j)
                value += w[j] * flux.value->coefficients[j];
            return value;
        };
        struct TractionPoint {
            double x, weight, discrete, reconstructed;
        };
        std::vector<TractionPoint> traction_points;
        double norm_h_squared = 0, norm_star_squared = 0;
        for (auto [center, data] : trace_temperature)
            for (std::size_t q = 0; q < kX.size(); ++q) {
                const auto h = cell_width.at(center);
                const auto x = center + h * (kX[q] - .5), weight = h * kW[q];
                // k=1 reports constant projected stress and consumes its conservative
                // cell temperature; Q2/k=2 consume the transferred P1 temperature.
                const auto gradient =
                    kind == pf::Kind::Prism1 && (center < .25 || center > .75) ? 0 : data.second;
                const auto discrete = data.first + gradient * (x - center),
                           star = reconstructed_temperature(x);
                traction_points.push_back({x, weight, discrete, star});
                norm_h_squared += weight * discrete * discrete;
                norm_star_squared += weight * star * star;
            }
        const auto nh = std::sqrt(norm_h_squared), ns = std::sqrt(norm_star_squared);
        std::vector<double> weights(hs.discrete.size());
        double offset = 0;
        for (const auto& point : traction_points) {
            const auto factor =
                kYoung * kAlpha * point.weight * (point.reconstructed + point.discrete) / (ns + nh);
            const auto w = primitive_weights(temperature, 3, point.x, -1);
            for (std::size_t j = 0; j < w.size(); ++j)
                weights[j] += factor * w[j];
            offset += factor * (at(temperature, point.x) - point.discrete);
        }
        auto traction_weights = weights;
        double traction_remainder = 0;
        for (std::size_t c = 0; c + 1 < temperature.x.size(); ++c) {
            double omitted = 0;
            for (std::size_t j = 0; j < 4; ++j)
                omitted += kLegendreCubic[j] * weights[4 * c + j];
            const auto defect = omitted / kLegendreCubic.back();
            traction_weights[4 * c + 3] -= defect;
            traction_remainder += std::abs(defect * flux.value->correction[4 * c + 3]);
        }
        const auto traction = estimate(hs,
                                       *flux.value,
                                       weights,
                                       offset,
                                       0,
                                       kYoung * kAlpha * nh,
                                       kYoung * kAlpha * std::sqrt(traction_integral()),
                                       traction_weights,
                                       traction_remainder);
        const std::array<Estimate, 3> goals{temp, warp, traction};
        const auto heat_energy = energy_error(temperature, false, quadratic);
        const std::array<std::array<double, 2>, 3> energy{
            std::array<double, 2>{heat_energy, flux.value->energy_bound},
            std::array<double, 2>{energy_error(mechanical, true, quadratic),
                                  stress.value->energy_bound},
            std::array<double, 2>{heat_energy, flux.value->energy_bound}};
        ad::LevelRecord record;
        record.peak_rss_mib = ad::process_peak_rss_mib().value;
        std::cout << "order=" << static_cast<int>(kind) << " level=" << level
                  << " cells=" << grid.cv_volume.size() << " full_dofs=" << u.displacement.size()
                  << " free_dofs=" << u.free_dofs << " rss_MiB=" << record.peak_rss_mib.value_or(0)
                  << '\n';
        require(record.peak_rss_mib.has_value(), "measured RSS is mandatory");
        for (std::size_t q = 0; q < 3; ++q) {
            record.qoi[q] = goals[q].q;
            record.counts[q] = q == 0 ? grid.cv_volume.size() : u.free_dofs;
            stop.equilibrated_eta[q] = goals[q].eq;
            stop.dwr_eta[q] = goals[q].dwr;
            stop.effectivity[q].levels.push_back(
                {goals[q].error, goals[q].eq, goals[q].dwr, energy[q][0], energy[q][1]});
            std::cout << " order=" << static_cast<int>(kind) << " level=" << level << " goal=" << q
                      << " error=" << goals[q].error << " eta_eq=" << goals[q].eq
                      << " eta_dwr=" << goals[q].dwr << " Ieq=" << goals[q].eq / goals[q].error
                      << " Idwr=" << goals[q].dwr / goals[q].error << '\n';
        }
        nonunit |= std::abs(traction.eq / traction.error - 1) > kNonunitEffectivityWitness;
        const auto scales = ad::qoi_scales(record.qoi, stop.characteristic);
        require(bool(scales), "physical characteristic scales are mandatory");
        for (std::size_t q = 0; q < 3; ++q)
            std::cout << "goal=" << q << " Q=" << record.qoi[q] << " scale=" << (*scales.value)[q]
                      << '\n';
        stop.history.push_back(record);
        report = ad::check_stop(stop);
        static constexpr std::array<const char*, 3> kName{
            "temperature_rise", "warpage", "traction"};
        for (std::size_t q = 0; q < 3; ++q)
            std::cout << "STEP order=" << static_cast<int>(kind) << " level=" << level
                      << " x_cells=" << axis.size() - 1 << " heat_cvs=" << grid.cv_volume.size()
                      << " mech_free_dofs=" << u.free_dofs
                      << " rss_MiB=" << record.peak_rss_mib.value_or(0) << " qoi="
                      << kName[q]
                      // rho from this level's own estimators: check_stop leaves later
                      // doors unset once an earlier clause fails.
                      << " rho_eq=" << goals[q].eq / (*scales.value)[q]
                      << " rho_dwr=" << goals[q].dwr / (*scales.value)[q]
                      << " gci=" << report.doors[q].gci_value << " tol=" << *stop.tol_rel[q]
                      << " rel_true_error=" << goals[q].error / (*scales.value)[q] << '\n';
        std::cout << "STEP order=" << static_cast<int>(kind) << " level=" << level
                  << " stop=" << report.converged << " reason=" << report.reason << '\n';
        require(record.peak_rss_mib.value_or(0) < ad::kMaximumPeakRssMiB, "15360 MiB cap");
        if (report.converged) {
            // Mesh-independent at stop: every analytic relative error is inside tol_rel.
            for (std::size_t q = 0; q < 3; ++q)
                require(goals[q].error / (*scales.value)[q] <= *stop.tol_rel[q],
                        "stopped QoI is within tol_rel of the analytic value");
            break;
        }
        if (level + 1 < kMaxLevels) {
            // Uniform theta=1 is fixed before the run. Indicators are the
            // reconstructed heat correction energy integrated in each leaf.
            // Indicators: reconstructed heat-flux AND stress correction energies
            // per leaf, each normalized by its total, summed per x-slab.
            std::map<double, double> slab_heat, slab_stress;
            for (const auto& leaf : background.leaves()) {
                const auto& b = leaf.box;
                const auto h = b.upper[0] - b.lower[0];
                for (std::size_t j = 0; j < kX.size(); ++j) {
                    const auto x = b.lower[0] + h * kX[j];
                    const auto wt = primitive_weights(temperature, 3, x, -1);
                    const auto wm = primitive_weights(mechanical, 3, x, -1);
                    double ct = 0, cm = 0;
                    for (std::size_t k = 0; k < wt.size(); ++k)
                        ct += wt[k] * flux.value->correction[k];
                    for (std::size_t k = 0; k < wm.size(); ++k)
                        cm += wm[k] * stress.value->correction[k];
                    slab_heat[b.lower[0]] += bg::volume(b) * kW[j] * ct * ct;
                    slab_stress[b.lower[0]] += bg::volume(b) * kW[j] * cm * cm;
                }
            }
            double total_heat = 0, total_stress = 0;
            for (auto [x, v] : slab_heat)
                total_heat += v;
            for (auto [x, v] : slab_stress)
                total_stress += v;
            require(total_heat > 0 && total_stress > 0, "nonzero marking indicators");
            std::vector<double> slabs, indicators;
            for (auto [x, v] : slab_heat) {
                slabs.push_back(x);
                indicators.push_back(v / total_heat + slab_stress.at(x) / total_stress);
            }
            auto marked = ad::doerfler(indicators, kMarkingTheta);
            require(bool(marked) && !marked.value->empty(), "estimator mark step");
            std::set<double> marked_slabs;
            for (auto i : *marked.value)
                marked_slabs.insert(slabs[i]);
            std::cout << "MARK order=" << static_cast<int>(kind) << " level=" << level
                      << " marked_slabs=" << marked_slabs.size() << "/" << slabs.size() << '\n';
            std::vector<bg::Request> requests;
            for (const auto& leaf : background.leaves())
                if (marked_slabs.count(leaf.box.lower[0]))
                    requests.push_back({leaf.id, bg::Split::InPlane});
            require(bool(background.refine(requests, cut)) && background.balanced(),
                    "mark/refine/M2 recut and 2:1 closure");
        }
    }
    require(nonunit, "effectivity is eta/independent true error and is allowed away from one");
    std::cout << "stop=" << report.converged << " reason=" << report.reason << '\n';
    for (const auto& door : report.doors)
        std::cout << "rho_eq=" << door.equilibrated_rho << " rho_dwr=" << door.dwr_rho
                  << " GCI=" << door.gci_value << " p=" << door.observed_order << '\n';
    if (require_convergence)
        require(report.converged, "all dimensionless estimator/effectivity/GCI doors must pass");
    else {
        // Independent formal GCI sign check on the stop window: the finest
        // three levels (Zhiwei 2026-12-02 11:10).
        bool oscillating = false;
        const std::size_t first_triple =
            stop.history.size() >= ad::kStopWindowLevels ? stop.history.size() - 1 : 0;
        for (std::size_t q = 0; q < 3; ++q)
            for (std::size_t i = std::max<std::size_t>(2, first_triple); i < stop.history.size();
                 ++i)
                oscillating |= (stop.history[i].qoi[q] - stop.history[i - 1].qoi[q]) *
                                   (stop.history[i - 1].qoi[q] - stop.history[i - 2].qoi[q]) <
                               0;
        require(!oscillating || !report.converged, "oscillating manufactured QoI must fail closed");
    }
    if (require_convergence) {
        stop.tol_rel[0].reset();
        require(!ad::check_stop(stop).converged, "missing threshold fails closed");
        stop.tol_rel[0] = kHeatDoor;
        stop.dwr_eta[1].reset();
        require(!ad::check_stop(stop).converged, "missing DWR fails closed");
    }
}
} // namespace
int main(int argc, char** argv) {
    PetscSession petsc(argc, argv);
    std::cout << std::setprecision(17);
    Suite suite;
    suite.run("production adaptive MMS stop k1", [] { run(pf::Kind::Prism1, 1, true); });
    suite.run("production adaptive MMS stop k2", [] { run(pf::Kind::Prism2, 1, true); });
    return suite.finish();
}
