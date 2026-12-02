// Step 1 of adapt-3d-estimators 1.0 (draft): 3-D directional tensor-product
// adaptivity for the production heat solve with cell-local equilibrated and
// goal-oriented (DWR) estimators for the temperature-rise QoI. Every choice
// below was fixed before the first run (see the draft contract).
#include "chipcae/adapt/stop.hpp"
#include "chipcae/solvers/fvm/grid.hpp"
#include "chipcae/solvers/fvm/thermal.hpp"
#include "fvm_test_util.hpp"

#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <vector>

using namespace fvm_test;
namespace ad = chipcae::adapt;
namespace {
// Confirmed tol_rel (Zhiwei 02:32) and the existing closed_loop constants only.
constexpr double kHeatDoor = .01;
constexpr double kEqLower = 1, kEqUpper = 3, kDwrLower = .5, kDwrUpper = 2, kTrendRoundoff = 2e-7;
constexpr double kEquilibriumDoor = 1e-10;
constexpr double kRootTolerance = 1e-10, kMaximumOrder = 20, kOrderNeighborhood = .5;
constexpr double kEffectiveOrder = 2, kMarkingTheta = .5;
constexpr std::size_t kSeed = 4, kMaxLevels = 12, kCellBudget = 200000;
// Thermal solve: algebraic error far below discretisation error.
constexpr double kThermalRtol = 1e-12;
constexpr int kThermalMaxIterations = 20000;
// Manufactured solution, fixed a priori.
constexpr std::array<double, 3> kCentre{.35, .6, .45};
constexpr double kWidth = .2, kSineAmplitude = .3;
// Prudhomme-Oden regularisation: box means of half-width epsilon and epsilon/2,
// Richardson-combined K = (16 J_{eps/2} - J_eps)/15 so that
// T(x0) = K(T) + (eps^2/30) f(x0) + O(eps^6) for -lap T = f.
constexpr double kMollifier = 1.0 / 16;
constexpr std::array<double, 2> kBoxHalfWidth{kMollifier / 2, kMollifier};
constexpr std::array<double, 2> kBoxWeight{16.0 / 15, -1.0 / 15};
// Enriched dual: continuous Q2 Galerkin on the same tensor mesh, Jacobi-PCG.
constexpr double kDualTolerance = 1e-12;
constexpr int kDualMaxIterations = 200000;
constexpr double kNewtonGradientDoor = 1e-13;
constexpr double kPi = 3.14159265358979323846;
// 5-point Gauss-Legendre on [0,1].
constexpr std::array<double, 5> kX{
    .046910077030668, .230765344947158, .5, .769234655052842, .953089922969332};
constexpr std::array<double, 5> kW{
    .118463442528095, .239314335249683, .284444444444444, .239314335249683, .118463442528095};
// 3-point Gauss-Legendre on [0,1] (exact for the tri-quadratic J_eps integrand).
constexpr std::array<double, 3> kX3{.112701665379258, .5, .887298334620742};
constexpr std::array<double, 3> kW3{5.0 / 18, 8.0 / 18, 5.0 / 18};

using P3 = std::array<double, 3>;
struct Jet {
    double v, d1, d2;
};
Jet phi(double x, double c) {
    const double p = 4 * x * (1 - x), dp = 4 - 8 * x, ddp = -8;
    const double s2 = kWidth * kWidth, r = x - c;
    const double e = std::exp(-r * r / (2 * s2)), de = -r / s2 * e,
                 dde = (r * r / (s2 * s2) - 1 / s2) * e;
    return {p * e, dp * e + p * de, ddp * e + 2 * dp * de + p * dde};
}
Jet sine(double x) {
    return {std::sin(kPi * x), kPi * std::cos(kPi * x), -kPi * kPi * std::sin(kPi * x)};
}
struct Exact {
    double value;
    P3 gradient;
    std::array<P3, 3> hessian;
    double laplacian;
};
Exact exact(const P3& x) {
    Exact out{};
    const std::array<std::array<Jet, 3>, 2> terms{
        {{phi(x[0], kCentre[0]), phi(x[1], kCentre[1]), phi(x[2], kCentre[2])},
         {sine(x[0]), sine(x[1]), sine(x[2])}}};
    const std::array<double, 2> amplitude{1, kSineAmplitude};
    for (std::size_t t = 0; t < 2; ++t) {
        const auto& j = terms[t];
        out.value += amplitude[t] * j[0].v * j[1].v * j[2].v;
        for (std::size_t a = 0; a < 3; ++a)
            for (std::size_t b = 0; b < 3; ++b) {
                double product = amplitude[t];
                for (std::size_t c = 0; c < 3; ++c) {
                    const int order = (c == a) + (c == b);
                    product *= order == 0 ? j[c].v : order == 1 ? j[c].d1 : j[c].d2;
                }
                out.hessian[a][b] += product;
            }
        for (std::size_t a = 0; a < 3; ++a) {
            double product = amplitude[t];
            for (std::size_t c = 0; c < 3; ++c)
                product *= c == a ? j[c].d1 : j[c].v;
            out.gradient[a] += product;
        }
    }
    out.laplacian = out.hessian[0][0] + out.hessian[1][1] + out.hessian[2][2];
    return out;
}
double source(const P3& x) {
    return -exact(x).laplacian; // k=1: -div grad T = f
}
// Exact maximiser by Newton on the analytic gradient/Hessian, seeded from a
// coarse sampling; the result is checked by its gradient norm.
P3 exact_maximiser() {
    P3 best{.5, .5, .5};
    double value = -1;
    for (int i = 1; i < 40; ++i)
        for (int j = 1; j < 40; ++j)
            for (int k = 1; k < 40; ++k) {
                const P3 x{i / 40.0, j / 40.0, k / 40.0};
                const double v = exact(x).value;
                if (v > value) {
                    value = v;
                    best = x;
                }
            }
    for (int it = 0; it < 100; ++it) {
        const auto e = exact(best);
        // Solve H dx = -g by Cramer's rule.
        const auto& h = e.hessian;
        const double det = h[0][0] * (h[1][1] * h[2][2] - h[1][2] * h[2][1]) -
                           h[0][1] * (h[1][0] * h[2][2] - h[1][2] * h[2][0]) +
                           h[0][2] * (h[1][0] * h[2][1] - h[1][1] * h[2][0]);
        require(det < 0 && std::isfinite(det), "exact maximum has a negative-definite Hessian");
        P3 dx{};
        for (std::size_t c = 0; c < 3; ++c) {
            auto m = h;
            for (std::size_t r = 0; r < 3; ++r)
                m[r][c] = -e.gradient[r];
            dx[c] = (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                     m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                     m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0])) /
                    det;
        }
        for (std::size_t c = 0; c < 3; ++c)
            best[c] += dx[c];
    }
    const auto g = exact(best).gradient;
    require(std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]) <= kNewtonGradientDoor,
            "exact maximiser converged");
    return best;
}

struct Mesh {
    std::array<std::vector<double>, 3> axis;
    std::size_t n(std::size_t d) const { return axis[d].size() - 1; }
    std::size_t cells() const { return n(0) * n(1) * n(2); }
    std::size_t id(std::size_t i, std::size_t j, std::size_t k) const {
        return i + n(0) * (j + n(1) * k);
    }
};
// RT0 lift of locally conservative face fluxes on one box, plus the
// separable quadratic potential with -grad p = sigma and mean T_cell.
struct CellField {
    P3 lo{}, h{};
    double mean{};
    P3 a{}, b{}; // sigma_d(t) = a_d + b_d t, t = x_d - lo_d
    double potential(const P3& x) const {
        double p = mean;
        for (std::size_t d = 0; d < 3; ++d) {
            const double t = x[d] - lo[d];
            p -= a[d] * t + b[d] * t * t / 2 - a[d] * h[d] / 2 - b[d] * h[d] * h[d] / 6;
        }
        return p;
    }
    // Exact maximiser of the separable quadratic on the box.
    std::pair<double, P3> maximum() const {
        P3 x{};
        for (std::size_t d = 0; d < 3; ++d) {
            auto g = [&](double t) { return -(a[d] * t + b[d] * t * t / 2); };
            double best_t = 0, best = g(0);
            if (g(h[d]) > best) {
                best = g(h[d]);
                best_t = h[d];
            }
            if (b[d] > 0) {
                const double t = -a[d] / b[d];
                if (t > 0 && t < h[d] && g(t) > best) {
                    best = g(t);
                    best_t = t;
                }
            }
            x[d] = lo[d] + best_t;
        }
        return {potential(x), x};
    }
};
struct Solve {
    std::vector<CellField> cells;
    double balance{};
    double face_jump{}; // production face_jump_max, reported (see contract)
};
Solve solve_heat(const Mesh& mesh, const std::vector<double>& q_vol_ijk) {
    auto arrays = boxes({mesh.axis[0], mesh.axis[1], mesh.axis[2]});
    auto grid = take(chipcae::solvers::fvm::build_grid(arrays), "production thermal grid");
    require(grid.cv_volume.size() == mesh.cells(), "one CV per tensor cell");
    namespace fv = chipcae::solvers::fvm;
    fv::ThermalProblem hp;
    hp.k.assign(grid.cv_volume.size(), {1, 1, 1});
    std::vector<std::size_t> ijk(grid.cv_volume.size());
    for (std::size_t cv = 0; cv < ijk.size(); ++cv) {
        std::array<std::size_t, 3> index{};
        for (std::size_t d = 0; d < 3; ++d) {
            const auto& ax = mesh.axis[d];
            const auto it = std::upper_bound(ax.begin(), ax.end(), grid.cv_centroid[cv][d]);
            require(it != ax.begin() && it != ax.end(), "CV centroid inside the tensor axes");
            index[d] = static_cast<std::size_t>(it - ax.begin() - 1);
        }
        ijk[cv] = mesh.id(index[0], index[1], index[2]);
        hp.q_vol.push_back(q_vol_ijk[ijk[cv]]);
    }
    hp.T_ref = 0;
    hp.preconditioner = "gamg";
    hp.rtol = kThermalRtol;
    hp.max_iter = kThermalMaxIterations;
    for (std::size_t f = 0; f < grid.faces.size(); ++f)
        if (grid.faces[f].hi < 0) {
            fv::ThermalBc bc{};
            bc.kind = fv::ThermalBc::Kind::Dirichlet;
            bc.target = "layer:solid";
            bc.face = f;
            bc.T = 0; // homogeneous: the manufactured T vanishes on the boundary
            hp.bcs.push_back(bc);
        }
    auto thermal =
        take(fv::solve_thermal(grid, arrays, hp, chipcae::Communicator::world()), "heat solve");
    // The solver's own two-sided cell balance is exact; the single-valued
    // (lo-side) face flux used for the H(div) lift differs from the hi side by
    // the algebraic error only, which enters the estimators explicitly below.
    require(thermal.cell_balance_max <= kEquilibriumDoor,
            "production face fluxes are locally conservative");
    Solve out;
    out.balance = thermal.cell_balance_max;
    out.face_jump = thermal.face_jump_max;
    out.cells.resize(mesh.cells());
    for (std::size_t cv = 0; cv < ijk.size(); ++cv) {
        auto& c = out.cells[ijk[cv]];
        c.mean = thermal.T_cell[cv];
        std::array<double, 3> lo_flux{}, hi_flux{};
        std::array<int, 3> seen{};
        const auto& centre = grid.cv_centroid[cv];
        for (auto o = grid.cv_face_off[cv]; o < grid.cv_face_off[cv + 1]; ++o) {
            const auto f = static_cast<std::size_t>(grid.cv_faces[static_cast<std::size_t>(o)]);
            const auto& face = grid.faces[f];
            const auto d = static_cast<std::size_t>(face.axis);
            // Outward total flux of -grad T from this CV through the face.
            const double out_flux = face.lo == static_cast<std::int64_t>(cv)
                                        ? thermal.face_flux[f]
                                        : -thermal.face_flux[f];
            (face.centroid[d] > centre[d] ? hi_flux : lo_flux)[d] = out_flux / face.area;
            ++seen[d];
        }
        require(seen == std::array<int, 3>{2, 2, 2}, "box CV has two conforming faces per axis");
        std::size_t index = ijk[cv];
        const std::size_t i = index % mesh.n(0), j = (index / mesh.n(0)) % mesh.n(1),
                          k = index / (mesh.n(0) * mesh.n(1));
        const std::array<std::size_t, 3> at{i, j, k};
        for (std::size_t d = 0; d < 3; ++d) {
            c.lo[d] = mesh.axis[d][at[d]];
            c.h[d] = mesh.axis[d][at[d] + 1] - c.lo[d];
            // sigma_d(lo) = -outflux_lo / A, sigma_d(hi) = +outflux_hi / A.
            c.a[d] = -lo_flux[d];
            c.b[d] = (hi_flux[d] + lo_flux[d]) / c.h[d];
        }
    }
    return out;
}
// Q2 Oswald average of the cell potentials, zero on the Dirichlet boundary.
struct Oswald {
    std::array<std::size_t, 3> m{};
    std::vector<double> value;
    std::size_t node(std::size_t I, std::size_t J, std::size_t K) const {
        return I + m[0] * (J + m[1] * K);
    }
};
Oswald oswald(const Mesh& mesh, const Solve& s) {
    Oswald o;
    for (std::size_t d = 0; d < 3; ++d)
        o.m[d] = 2 * mesh.n(d) + 1;
    o.value.assign(o.m[0] * o.m[1] * o.m[2], 0);
    std::vector<int> count(o.value.size(), 0);
    for (std::size_t k = 0; k < mesh.n(2); ++k)
        for (std::size_t j = 0; j < mesh.n(1); ++j)
            for (std::size_t i = 0; i < mesh.n(0); ++i) {
                const auto& c = s.cells[mesh.id(i, j, k)];
                for (std::size_t a = 0; a < 3; ++a)
                    for (std::size_t b = 0; b < 3; ++b)
                        for (std::size_t e = 0; e < 3; ++e) {
                            const P3 x{c.lo[0] + a * c.h[0] / 2,
                                       c.lo[1] + b * c.h[1] / 2,
                                       c.lo[2] + e * c.h[2] / 2};
                            const auto n = o.node(2 * i + a, 2 * j + b, 2 * k + e);
                            o.value[n] += c.potential(x);
                            ++count[n];
                        }
            }
    for (std::size_t K = 0; K < o.m[2]; ++K)
        for (std::size_t J = 0; J < o.m[1]; ++J)
            for (std::size_t I = 0; I < o.m[0]; ++I) {
                const auto n = o.node(I, J, K);
                const bool boundary = I == 0 || J == 0 || K == 0 || I + 1 == o.m[0] ||
                                      J + 1 == o.m[1] || K + 1 == o.m[2];
                o.value[n] = boundary ? 0 : o.value[n] / count[n];
            }
    return o;
}
// Tri-quadratic Lagrange value and gradient of the Oswald field on cell (i,j,k).
struct Q2 {
    double value;
    P3 gradient;
};
Q2 q2(
    const Oswald& o, const CellField& c, std::size_t i, std::size_t j, std::size_t k, const P3& x) {
    std::array<std::array<double, 3>, 3> l{}, dl{};
    for (std::size_t d = 0; d < 3; ++d) {
        const double t = (x[d] - c.lo[d]) / c.h[d];
        l[d] = {2 * (t - .5) * (t - 1), -4 * t * (t - 1), 2 * t * (t - .5)};
        dl[d] = {(4 * t - 3) / c.h[d], (4 - 8 * t) / c.h[d], (4 * t - 1) / c.h[d]};
    }
    Q2 out{0, {0, 0, 0}};
    for (std::size_t a = 0; a < 3; ++a)
        for (std::size_t b = 0; b < 3; ++b)
            for (std::size_t e = 0; e < 3; ++e) {
                const double v = o.value[o.node(2 * i + a, 2 * j + b, 2 * k + e)];
                out.value += v * l[0][a] * l[1][b] * l[2][e];
                out.gradient[0] += v * dl[0][a] * l[1][b] * l[2][e];
                out.gradient[1] += v * l[0][a] * dl[1][b] * l[2][e];
                out.gradient[2] += v * l[0][a] * l[1][b] * dl[2][e];
            }
    return out;
}
// Continuous Q2 Galerkin solve of -lap z = j on the tensor mesh (z = 0 on the
// boundary), matrix-free with tensor-product element matrices.
struct Line {
    std::array<std::array<double, 3>, 3> k, m;
};
Line line(double h) {
    Line l{};
    const double ks[3][3] = {{7, -8, 1}, {-8, 16, -8}, {1, -8, 7}};
    const double ms[3][3] = {{4, 2, -1}, {2, 16, 2}, {-1, 2, 4}};
    for (int a = 0; a < 3; ++a)
        for (int b = 0; b < 3; ++b) {
            l.k[a][b] = ks[a][b] / (3 * h);
            l.m[a][b] = ms[a][b] * h / 30;
        }
    return l;
}
Oswald solve_q2(const Mesh& mesh, const std::vector<double>& load) {
    Oswald z;
    for (std::size_t d = 0; d < 3; ++d)
        z.m[d] = 2 * mesh.n(d) + 1;
    const std::size_t total = z.m[0] * z.m[1] * z.m[2];
    require(load.size() == total, "Q2 load size");
    std::vector<char> fixed(total, 0);
    for (std::size_t K = 0; K < z.m[2]; ++K)
        for (std::size_t J = 0; J < z.m[1]; ++J)
            for (std::size_t I = 0; I < z.m[0]; ++I)
                fixed[z.node(I, J, K)] = I == 0 || J == 0 || K == 0 || I + 1 == z.m[0] ||
                                         J + 1 == z.m[1] || K + 1 == z.m[2];
    std::array<std::vector<Line>, 3> lines;
    for (std::size_t d = 0; d < 3; ++d)
        for (std::size_t i = 0; i < mesh.n(d); ++i)
            lines[d].push_back(line(mesh.axis[d][i + 1] - mesh.axis[d][i]));
    // Sum-factorised element action: y += (Kx(x)My(x)Mz + Mx(x)Ky(x)Mz + Mx(x)My(x)Kz) u.
    auto apply = [&](const std::vector<double>& x, std::vector<double>& y) {
        std::fill(y.begin(), y.end(), 0.0);
        for (std::size_t k = 0; k < mesh.n(2); ++k)
            for (std::size_t j = 0; j < mesh.n(1); ++j)
                for (std::size_t i = 0; i < mesh.n(0); ++i) {
                    const std::array<const Line*, 3> l{&lines[0][i], &lines[1][j], &lines[2][k]};
                    double u[3][3][3];
                    std::array<std::size_t, 27> ids{};
                    for (std::size_t a = 0; a < 3; ++a)
                        for (std::size_t b = 0; b < 3; ++b)
                            for (std::size_t e = 0; e < 3; ++e) {
                                const auto n = z.node(2 * i + a, 2 * j + b, 2 * k + e);
                                ids[9 * a + 3 * b + e] = n;
                                u[a][b][e] = fixed[n] ? 0.0 : x[n];
                            }
                    double out[3][3][3] = {};
                    for (int term = 0; term < 3; ++term) {
                        const auto& A = term == 0 ? l[0]->k : l[0]->m;
                        const auto& B = term == 1 ? l[1]->k : l[1]->m;
                        const auto& C = term == 2 ? l[2]->k : l[2]->m;
                        double t1[3][3][3] = {}, t2[3][3][3] = {};
                        for (int a = 0; a < 3; ++a)
                            for (int b = 0; b < 3; ++b)
                                for (int e = 0; e < 3; ++e)
                                    for (int q = 0; q < 3; ++q)
                                        t1[a][b][e] += C[e][q] * u[a][b][q];
                        for (int a = 0; a < 3; ++a)
                            for (int b = 0; b < 3; ++b)
                                for (int e = 0; e < 3; ++e)
                                    for (int q = 0; q < 3; ++q)
                                        t2[a][b][e] += B[b][q] * t1[a][q][e];
                        for (int a = 0; a < 3; ++a)
                            for (int b = 0; b < 3; ++b)
                                for (int e = 0; e < 3; ++e)
                                    for (int q = 0; q < 3; ++q)
                                        out[a][b][e] += A[a][q] * t2[q][b][e];
                    }
                    for (std::size_t a = 0; a < 3; ++a)
                        for (std::size_t b = 0; b < 3; ++b)
                            for (std::size_t e = 0; e < 3; ++e) {
                                const auto n = ids[9 * a + 3 * b + e];
                                if (!fixed[n])
                                    y[n] += out[a][b][e];
                            }
                }
    };
    std::vector<double> diagonal(total, 0.0);
    for (std::size_t k = 0; k < mesh.n(2); ++k)
        for (std::size_t j = 0; j < mesh.n(1); ++j)
            for (std::size_t i = 0; i < mesh.n(0); ++i) {
                const auto &lx = lines[0][i], &ly = lines[1][j], &lz = lines[2][k];
                for (std::size_t a = 0; a < 3; ++a)
                    for (std::size_t b = 0; b < 3; ++b)
                        for (std::size_t e = 0; e < 3; ++e)
                            diagonal[z.node(2 * i + a, 2 * j + b, 2 * k + e)] +=
                                lx.k[a][a] * ly.m[b][b] * lz.m[e][e] +
                                lx.m[a][a] * ly.k[b][b] * lz.m[e][e] +
                                lx.m[a][a] * ly.m[b][b] * lz.k[e][e];
            }
    std::vector<double> x(total, 0.0), r(total), zv(total), p(total), ap(total);
    double rhs2 = 0;
    for (std::size_t n = 0; n < total; ++n) {
        r[n] = fixed[n] ? 0.0 : load[n];
        rhs2 += r[n] * r[n];
        if (!fixed[n])
            require(diagonal[n] > 0, "positive Q2 diagonal");
    }
    const double rhs_norm = std::sqrt(rhs2);
    require(rhs_norm > 0 && std::isfinite(rhs_norm), "nonzero dual load");
    for (std::size_t n = 0; n < total; ++n)
        zv[n] = fixed[n] ? 0.0 : r[n] / diagonal[n];
    p = zv;
    double rz = 0;
    for (std::size_t n = 0; n < total; ++n)
        rz += r[n] * zv[n];
    bool solved = false;
    for (int it = 0; it < kDualMaxIterations; ++it) {
        double rr = 0;
        for (double v : r)
            rr += v * v;
        if (std::sqrt(rr) <= kDualTolerance * rhs_norm) {
            solved = true;
            break;
        }
        apply(p, ap);
        double pap = 0;
        for (std::size_t n = 0; n < total; ++n)
            pap += p[n] * ap[n];
        const double alpha = rz / pap;
        require(std::isfinite(alpha) && alpha > 0, "dual PCG breakdown");
        for (std::size_t n = 0; n < total; ++n) {
            x[n] += alpha * p[n];
            r[n] -= alpha * ap[n];
            zv[n] = fixed[n] ? 0.0 : r[n] / diagonal[n];
        }
        double next = 0;
        for (std::size_t n = 0; n < total; ++n)
            next += r[n] * zv[n];
        const double beta = next / rz;
        rz = next;
        for (std::size_t n = 0; n < total; ++n)
            p[n] = zv[n] + beta * p[n];
    }
    require(solved, "dual Q2 PCG converged");
    // True residual, independent of the recurrence; R5 door 1e-7.
    apply(x, ap);
    double residual2 = 0;
    for (std::size_t n = 0; n < total; ++n)
        if (!fixed[n])
            residual2 += (ap[n] - load[n]) * (ap[n] - load[n]);
    require(std::sqrt(residual2) <= 1e-7 * rhs_norm, "dual Q2 true residual (R5 1e-7)");
    for (std::size_t n = 0; n < total; ++n)
        if (fixed[n])
            x[n] = 0;
    z.value = std::move(x);
    return z;
}
struct Level {
    std::size_t cells{};
    std::array<std::size_t, 3> per_direction{};
    double q{}, error{}, eq{}, dwr{}, balance{};
    std::uint64_t rss{};
};
void run() {
    const P3 x_star = exact_maximiser();
    const double q_exact = exact(x_star).value; // T_ref = 0
    std::cout << "exact maximiser=(" << x_star[0] << "," << x_star[1] << "," << x_star[2]
              << ") Q=" << q_exact << '\n';
    Mesh mesh{{uniform(static_cast<int>(kSeed)),
               uniform(static_cast<int>(kSeed)),
               uniform(static_cast<int>(kSeed))}};
    std::vector<double> history_q;
    std::vector<std::size_t> history_n;
    ad::EffectivityEvidence evidence{ad::ReferenceOrigin::Manufactured, {}};
    const ad::EffectivityPolicy policy{
        kEqLower, kEqUpper, kDwrLower, kDwrUpper, kTrendRoundoff, std::nullopt, std::nullopt};
    const ad::GciPolicy gci_policy{
        kEffectiveOrder, kOrderNeighborhood, kRootTolerance, kMaximumOrder};
    bool converged = false;
    for (std::size_t level = 0; level < kMaxLevels && !converged; ++level) {
        require(mesh.cells() <= kCellBudget, "thermal CV budget");
        const auto nx = mesh.n(0), ny = mesh.n(1), nz = mesh.n(2);
        // Cell means of f by the 5-point tensor rule; Pi0 f uses the same rule.
        std::vector<double> q_vol(mesh.cells());
        std::vector<double> primal_load((2 * nx + 1) * (2 * ny + 1) * (2 * nz + 1), 0.0);
        double source_power = 0;
        for (std::size_t k = 0; k < nz; ++k)
            for (std::size_t j = 0; j < ny; ++j)
                for (std::size_t i = 0; i < nx; ++i) {
                    const P3 lo{mesh.axis[0][i], mesh.axis[1][j], mesh.axis[2][k]};
                    const P3 h{mesh.axis[0][i + 1] - lo[0],
                               mesh.axis[1][j + 1] - lo[1],
                               mesh.axis[2][k + 1] - lo[2]};
                    double mean = 0;
                    for (std::size_t a = 0; a < 5; ++a)
                        for (std::size_t b = 0; b < 5; ++b)
                            for (std::size_t e = 0; e < 5; ++e)
                                mean += kW[a] * kW[b] * kW[e] *
                                        source({lo[0] + kX[a] * h[0],
                                                lo[1] + kX[b] * h[1],
                                                lo[2] + kX[e] * h[2]});
                    q_vol[mesh.id(i, j, k)] = mean;
                    // Enriched (Q2 Galerkin) primal load, same 5-point rule.
                    for (std::size_t a = 0; a < 5; ++a)
                        for (std::size_t b = 0; b < 5; ++b)
                            for (std::size_t e = 0; e < 5; ++e) {
                                const std::array<double, 3> tt{kX[a], kX[b], kX[e]};
                                const double w = kW[a] * kW[b] * kW[e] * h[0] * h[1] * h[2] *
                                                 source({lo[0] + kX[a] * h[0],
                                                         lo[1] + kX[b] * h[1],
                                                         lo[2] + kX[e] * h[2]});
                                std::array<std::array<double, 3>, 3> l{};
                                for (std::size_t d = 0; d < 3; ++d)
                                    l[d] = {2 * (tt[d] - .5) * (tt[d] - 1),
                                            -4 * tt[d] * (tt[d] - 1),
                                            2 * tt[d] * (tt[d] - .5)};
                                for (std::size_t a2 = 0; a2 < 3; ++a2)
                                    for (std::size_t b2 = 0; b2 < 3; ++b2)
                                        for (std::size_t e2 = 0; e2 < 3; ++e2)
                                            primal_load[(2 * i + a2) +
                                                        (2 * nx + 1) *
                                                            ((2 * j + b2) +
                                                             (2 * ny + 1) * (2 * k + e2))] +=
                                                w * l[0][a2] * l[1][b2] * l[2][e2];
                            }
                    source_power += std::abs(mean) * h[0] * h[1] * h[2];
                }
        const auto primal = solve_heat(mesh, q_vol);
        const auto s = oswald(mesh, primal);
        // Q_h and x0 from the exact maxima of the separable cell potentials.
        double q_h = -INFINITY;
        P3 x0{};
        for (const auto& c : primal.cells) {
            const auto [v, x] = c.maximum();
            if (v > q_h) {
                q_h = v;
                x0 = x;
            }
        }
        for (std::size_t d = 0; d < 3; ++d)
            require(x0[d] - kMollifier > 0 && x0[d] + kMollifier < 1,
                    "mollifier box inside the domain");
        // Dual source j = sum_b w_b rho_b 1_{box_b}: cell means, L2 oscillation,
        // and the Q2 load integrated exactly on each box/cell overlap.
        std::array<double, 2> density{};
        for (std::size_t b = 0; b < 2; ++b)
            density[b] = kBoxWeight[b] / std::pow(2 * kBoxHalfWidth[b], 3);
        std::vector<double> j_mean(mesh.cells()), j_oscillation(mesh.cells());
        std::vector<double> q2_load(s.value.size(), 0.0);
        for (std::size_t k = 0; k < nz; ++k)
            for (std::size_t j = 0; j < ny; ++j)
                for (std::size_t i = 0; i < nx; ++i) {
                    const std::array<std::size_t, 3> at{i, j, k};
                    P3 lo{}, h{};
                    for (std::size_t d = 0; d < 3; ++d) {
                        lo[d] = mesh.axis[d][at[d]];
                        h[d] = mesh.axis[d][at[d] + 1] - lo[d];
                    }
                    const double volume = h[0] * h[1] * h[2];
                    std::array<double, 2> part{};
                    for (std::size_t b = 0; b < 2; ++b) {
                        P3 blo{}, bhi{};
                        double sub = 1;
                        for (std::size_t d = 0; d < 3; ++d) {
                            blo[d] = std::max(lo[d], x0[d] - kBoxHalfWidth[b]);
                            bhi[d] = std::min(lo[d] + h[d], x0[d] + kBoxHalfWidth[b]);
                            sub *= std::max(0.0, bhi[d] - blo[d]);
                        }
                        part[b] = sub;
                        if (!(sub > 0))
                            continue;
                        for (std::size_t a = 0; a < 3; ++a)
                            for (std::size_t c = 0; c < 3; ++c)
                                for (std::size_t e = 0; e < 3; ++e) {
                                    const P3 x{blo[0] + kX3[a] * (bhi[0] - blo[0]),
                                               blo[1] + kX3[c] * (bhi[1] - blo[1]),
                                               blo[2] + kX3[e] * (bhi[2] - blo[2])};
                                    const double w = density[b] * kW3[a] * kW3[c] * kW3[e] * sub;
                                    std::array<std::array<double, 3>, 3> l{};
                                    for (std::size_t d = 0; d < 3; ++d) {
                                        const double tt = (x[d] - lo[d]) / h[d];
                                        l[d] = {2 * (tt - .5) * (tt - 1),
                                                -4 * tt * (tt - 1),
                                                2 * tt * (tt - .5)};
                                    }
                                    for (std::size_t a2 = 0; a2 < 3; ++a2)
                                        for (std::size_t b2 = 0; b2 < 3; ++b2)
                                            for (std::size_t e2 = 0; e2 < 3; ++e2)
                                                q2_load[s.node(
                                                    2 * i + a2, 2 * j + b2, 2 * k + e2)] +=
                                                    w * l[0][a2] * l[1][b2] * l[2][e2];
                                }
                    }
                    // Inner box (both weights), outer shell (outer weight), rest 0.
                    const double inner = density[0] + density[1], shell = density[1];
                    const double mean = (inner * part[0] + shell * (part[1] - part[0])) / volume;
                    j_mean[mesh.id(i, j, k)] = mean;
                    j_oscillation[mesh.id(i, j, k)] =
                        std::sqrt(part[0] * (inner - mean) * (inner - mean) +
                                  (part[1] - part[0]) * (shell - mean) * (shell - mean) +
                                  (volume - part[1]) * mean * mean);
                }
        // FV dual: its RT0 flux tau_h gives the guaranteed bound on |grad(z - z~)|.
        const auto dual = solve_heat(mesh, j_mean);
        // Enriched dual z~: Q2 Galerkin on the same mesh.
        const auto z = solve_q2(mesh, q2_load);

        // Cell-local terms.
        std::vector<double> zeta(mesh.cells());
        double alg2 = 0, nc2 = 0, osc2 = 0, dual_flux2 = 0, dual_osc2 = 0, j_s = 0;
        double report_err_p2 = 0, report_err_s2 = 0; // MMS energy errors for I_E
        std::vector<double> nc_k(mesh.cells()), osc_k(mesh.cells()), dual_k(mesh.cells()),
            pair_k(mesh.cells());
        for (std::size_t k = 0; k < nz; ++k)
            for (std::size_t j = 0; j < ny; ++j)
                for (std::size_t i = 0; i < nx; ++i) {
                    const auto id = mesh.id(i, j, k);
                    const auto& c = primal.cells[id];
                    const auto& cz = dual.cells[id];
                    const double volume = c.h[0] * c.h[1] * c.h[2];
                    double mean_z = 0;
                    for (std::size_t a = 0; a < 5; ++a)
                        for (std::size_t b = 0; b < 5; ++b)
                            for (std::size_t e = 0; e < 5; ++e) {
                                const P3 x{c.lo[0] + kX[a] * c.h[0],
                                           c.lo[1] + kX[b] * c.h[1],
                                           c.lo[2] + kX[e] * c.h[2]};
                                mean_z += kW[a] * kW[b] * kW[e] * q2(z, c, i, j, k, x).value;
                            }
                    const double algebraic = q_vol[id] - (c.b[0] + c.b[1] + c.b[2]);
                    alg2 += algebraic * algebraic * volume;
                    double p = 0, nc = 0, osc = 0, df = 0;
                    for (std::size_t a = 0; a < 5; ++a)
                        for (std::size_t b = 0; b < 5; ++b)
                            for (std::size_t e = 0; e < 5; ++e) {
                                const P3 x{c.lo[0] + kX[a] * c.h[0],
                                           c.lo[1] + kX[b] * c.h[1],
                                           c.lo[2] + kX[e] * c.h[2]};
                                const double w = kW[a] * kW[b] * kW[e] * volume;
                                const auto sh = q2(s, c, i, j, k, x);
                                const auto zh = q2(z, c, i, j, k, x);
                                const double df_val = source(x) - q_vol[id];
                                // MMS-only energy errors of the lifted flux (I_E, a
                                // diagnostic since 13:45) and of the Oswald potential
                                // (report-only), against the exact gradient.
                                const auto ex = exact(x);
                                // (f - div sigma_h) = (f - Pi0 f) + algebraic residual.
                                p += w * (df_val * (zh.value - mean_z) + algebraic * zh.value);
                                osc += w * df_val * df_val;
                                for (std::size_t d = 0; d < 3; ++d) {
                                    const double t = x[d] - c.lo[d];
                                    // grad p~ = -sigma_h
                                    const double grad_p = -(c.a[d] + c.b[d] * t);
                                    const double tau = cz.a[d] + cz.b[d] * t;
                                    p += w * (grad_p - sh.gradient[d]) * zh.gradient[d];
                                    nc += w * (grad_p - sh.gradient[d]) * (grad_p - sh.gradient[d]);
                                    report_err_p2 +=
                                        w * (ex.gradient[d] - grad_p) * (ex.gradient[d] - grad_p);
                                    report_err_s2 += w * (ex.gradient[d] - sh.gradient[d]) *
                                                     (ex.gradient[d] - sh.gradient[d]);
                                    df += w * (zh.gradient[d] + tau) * (zh.gradient[d] + tau);
                                }
                            }
                    const double diameter =
                        std::sqrt(c.h[0] * c.h[0] + c.h[1] * c.h[1] + c.h[2] * c.h[2]);
                    const double osc_k_value = diameter / kPi * std::sqrt(osc);
                    const double dual_osc = diameter / kPi * j_oscillation[id];
                    nc_k[id] = std::sqrt(nc);
                    osc_k[id] = osc_k_value;
                    dual_k[id] = std::sqrt(df) + dual_osc;
                    pair_k[id] = p;
                    nc2 += nc;
                    osc2 += osc_k_value * osc_k_value;
                    dual_flux2 += df;
                    dual_osc2 += dual_osc * dual_osc;
                    // K(s_h): exact 3-point rule on each box/cell overlap.
                    for (std::size_t bx = 0; bx < 2; ++bx) {
                        P3 lo{}, hi{};
                        double sub = 1;
                        for (std::size_t d = 0; d < 3; ++d) {
                            lo[d] = std::max(c.lo[d], x0[d] - kBoxHalfWidth[bx]);
                            hi[d] = std::min(c.lo[d] + c.h[d], x0[d] + kBoxHalfWidth[bx]);
                            sub *= std::max(0.0, hi[d] - lo[d]);
                        }
                        if (!(sub > 0))
                            continue;
                        for (std::size_t a = 0; a < 3; ++a)
                            for (std::size_t b = 0; b < 3; ++b)
                                for (std::size_t e = 0; e < 3; ++e) {
                                    const P3 x{lo[0] + kX3[a] * (hi[0] - lo[0]),
                                               lo[1] + kX3[b] * (hi[1] - lo[1]),
                                               lo[2] + kX3[e] * (hi[2] - lo[2])};
                                    j_s += density[bx] * kW3[a] * kW3[b] * kW3[e] * sub *
                                           q2(s, c, i, j, k, x).value;
                                }
                    }
                }
        // Friedrichs constant of the unit cube, 1/(pi*sqrt(3)), bounds the
        // algebraic-residual pairing by its L2 norm times |grad(z - z~)|.
        const double eta_primal =
            std::sqrt(nc2) + std::sqrt(osc2) + std::sqrt(alg2) / (kPi * std::sqrt(3.0));
        const double eta_dual = std::sqrt(dual_flux2) + std::sqrt(dual_osc2);
        // Moving-maximum correction (known signed offset): with the enriched Q2
        // primal T2, T(x*) - T(x0) ~ g^T (-H)^{-1} g / 2, g = grad T2(x0), H = hess T2(x0).
        const auto t2 = solve_q2(mesh, primal_load);
        double moving = 0;
        {
            std::array<std::size_t, 3> at{};
            for (std::size_t d = 0; d < 3; ++d) {
                const auto& ax = mesh.axis[d];
                auto it = std::upper_bound(ax.begin(), ax.end(), x0[d]);
                if (it == ax.end())
                    --it;
                at[d] = static_cast<std::size_t>(std::max<std::ptrdiff_t>(it - ax.begin() - 1, 0));
            }
            P3 lo{}, h{};
            for (std::size_t d = 0; d < 3; ++d) {
                lo[d] = mesh.axis[d][at[d]];
                h[d] = mesh.axis[d][at[d] + 1] - lo[d];
            }
            std::array<std::array<double, 3>, 3> l{}, dl{}, ddl{};
            for (std::size_t d = 0; d < 3; ++d) {
                const double tt = (x0[d] - lo[d]) / h[d];
                l[d] = {2 * (tt - .5) * (tt - 1), -4 * tt * (tt - 1), 2 * tt * (tt - .5)};
                dl[d] = {(4 * tt - 3) / h[d], (4 - 8 * tt) / h[d], (4 * tt - 1) / h[d]};
                ddl[d] = {4 / (h[d] * h[d]), -8 / (h[d] * h[d]), 4 / (h[d] * h[d])};
            }
            P3 g{};
            std::array<P3, 3> hess{};
            for (std::size_t a = 0; a < 3; ++a)
                for (std::size_t b = 0; b < 3; ++b)
                    for (std::size_t e = 0; e < 3; ++e) {
                        const double v =
                            t2.value[t2.node(2 * at[0] + a, 2 * at[1] + b, 2 * at[2] + e)];
                        const std::array<std::size_t, 3> idx{a, b, e};
                        for (std::size_t p1 = 0; p1 < 3; ++p1) {
                            double gp = v;
                            for (std::size_t d = 0; d < 3; ++d)
                                gp *= d == p1 ? dl[d][idx[d]] : l[d][idx[d]];
                            g[p1] += gp;
                            for (std::size_t p2 = 0; p2 < 3; ++p2) {
                                double hp = v;
                                for (std::size_t d = 0; d < 3; ++d) {
                                    const int order = (d == p1) + (d == p2);
                                    hp *= order == 0   ? l[d][idx[d]]
                                          : order == 1 ? dl[d][idx[d]]
                                                       : ddl[d][idx[d]];
                                }
                                hess[p1][p2] += hp;
                            }
                        }
                    }
            // -H must be SPD (leading minors) at a discrete maximum; else fail closed.
            const auto& m = hess;
            const double m1 = -m[0][0], m2 = m[0][0] * m[1][1] - m[0][1] * m[1][0];
            const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                               m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                               m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
            require(m1 > 0 && m2 > 0 && det < 0, "enriched Hessian negative definite at x0");
            // Solve (-H) y = g by Cramer's rule, moving = g.y / 2.
            P3 y{};
            for (std::size_t c = 0; c < 3; ++c) {
                auto a = m;
                for (std::size_t r = 0; r < 3; ++r)
                    a[r][c] = -g[r];
                y[c] = (a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                        a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                        a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0])) /
                       det;
            }
            moving = .5 * (g[0] * y[0] + g[1] * y[1] + g[2] * y[2]);
            require(std::isfinite(moving) && moving >= 0, "moving-maximum correction");
        }
        const double offset = moving + j_s - q_h + kMollifier * kMollifier / 30 * source(x0);
        // DWR: residual entries are the cell pairings with unit weights.
        std::vector<double> ones(mesh.cells(), 1.0);
        const auto dwr = ad::dwr(pair_k, ones, offset, 0.0);
        const auto eq = ad::dwr(pair_k, ones, offset, eta_primal * eta_dual);
        require(bool(dwr) && bool(eq), "both estimator families assembled");
        for (std::size_t id = 0; id < mesh.cells(); ++id)
            zeta[id] = std::abs(pair_k[id]) + (nc_k[id] + osc_k[id]) * dual_k[id];
        const double error = std::abs(q_exact - q_h);
        // Zhiwei 2026-12-02 15:26: exactly |Q_fine|, no characteristic floor.
        const double scale = std::abs(q_h);
        require(std::isfinite(scale) && scale > 0, "nonzero finite |Q| denominator");
        history_q.push_back(q_h);
        history_n.push_back(mesh.cells());
        // Energy-norm evidence (MMS only): eta_primal vs the exact flux error is
        // reported as a diagnostic (Zhiwei 2026-12-02 13:45); the goal product
        // bound is report-only.
        evidence.levels.push_back(
            {error, eq.value->eta, dwr.value->eta, std::sqrt(report_err_p2), eta_primal});
        const auto rss = ad::process_peak_rss_mib();
        require(bool(rss), "peak RSS measured");
        const double rho_eq = eq.value->eta / scale, rho_dwr = dwr.value->eta / scale;
        std::string reason = "passed";
        bool door = true;
        double gci_value = 0, p_obs = 0;
        if (*rss.value > ad::kMaximumPeakRssMiB) {
            reason = "peak RSS exceeds " + std::to_string(ad::kMaximumPeakRssMiB) + " MiB";
            door = false;
        }
        // Zhiwei 2026-12-02 13:45: I_E / I_dwr bands are MMS diagnostics only,
        // never a fail-closed reason; the door uses truth-free rho_dwr and
        // GCI/Stern on the finest three levels with the existing tol.
        (void)ad::verify_effectivity(evidence, policy);
        const auto g = ad::gci(history_q, history_n, scale, gci_policy);
        if (door && !g) {
            reason = g.error;
            door = false;
        }
        if (g) {
            gci_value = g.value->value;
            p_obs = g.value->observed_order;
        }
        if (door && !(rho_dwr <= kHeatDoor && gci_value <= kHeatDoor)) {
            reason = "temperature-rise door failed";
            door = false;
        }
        std::cout << "STEP level=" << level << " nx=" << nx << " ny=" << ny << " nz=" << nz
                  << " cvs=" << mesh.cells() << " source_power=" << source_power << " Q=" << q_h
                  << " rel_true_error=" << error / scale << " rho_eq=" << rho_eq
                  << " rho_dwr=" << rho_dwr << " I_eq=" << eq.value->eta / error
                  << " I_dwr=" << dwr.value->eta / error << " gci=" << gci_value
                  << " p_obs=" << p_obs << " eta_primal=" << eta_primal << " eta_dual=" << eta_dual
                  << " balance=" << primal.balance << " face_jump=" << primal.face_jump
                  << " dual_face_jump=" << dual.face_jump
                  << " alg_term=" << std::sqrt(alg2) / (kPi * std::sqrt(3.0))
                  << " I_E=" << eta_primal / std::sqrt(report_err_p2)
                  << " I_E_oswald_report=" << eta_primal / std::sqrt(report_err_s2)
                  << " rss_MiB=" << *rss.value << " stop=" << door << " reason=" << reason
                  << std::endl;
        if (door) {
            require(error / scale <= kHeatDoor, "stopped temperature rise meets tol_rel truly");
            converged = true;
            break;
        }
        // Directional Doerfler over the union of x/y/z slab indicators.
        std::vector<double> slabs(nx + ny + nz, 0.0);
        for (std::size_t k = 0; k < nz; ++k)
            for (std::size_t j = 0; j < ny; ++j)
                for (std::size_t i = 0; i < nx; ++i) {
                    const double z2 = zeta[mesh.id(i, j, k)] * zeta[mesh.id(i, j, k)];
                    slabs[i] += z2;
                    slabs[nx + j] += z2;
                    slabs[nx + ny + k] += z2;
                }
        const auto marked = ad::doerfler(slabs, kMarkingTheta);
        require(bool(marked) && !marked.value->empty(), "Doerfler marks slabs");
        std::array<std::vector<double>, 3> next = mesh.axis;
        std::array<std::size_t, 3> count{};
        for (auto m : *marked.value) {
            const std::size_t d = m < nx ? 0 : m < nx + ny ? 1 : 2;
            const std::size_t i = d == 0 ? m : d == 1 ? m - nx : m - nx - ny;
            next[d].push_back(.5 * (mesh.axis[d][i] + mesh.axis[d][i + 1]));
            ++count[d];
        }
        for (auto& ax : next)
            std::sort(ax.begin(), ax.end());
        std::cout << "MARK level=" << level << " bisected_x=" << count[0]
                  << " bisected_y=" << count[1] << " bisected_z=" << count[2] << '\n';
        mesh.axis = next;
    }
    require(converged, "temperature-rise door must pass within the level cap");
}
} // namespace
int main(int argc, char** argv) {
    PetscSession petsc(argc, argv);
    std::cout << std::setprecision(10);
    Suite suite;
    suite.run("adaptive 3-D thermal MMS temperature-rise stop", [] { run(); });
    return suite.finish();
}
