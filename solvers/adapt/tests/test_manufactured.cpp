#include "chipcae/adapt/background.hpp"
#include "common.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <numeric>

using namespace chipcae::adapt;
using namespace chipcae::adapt::private_adapter;
using namespace test;

// Independent polynomial MMS on a unit box, invariant in y,z. The elastic
// subspace is anti-plane u=(0,0,g(x)), mu=1, symmetric sigma_xz=sigma_zx=g'.
// u_h is the independently solved 1D conforming Galerkin field, extruded over
// the background. This intentionally tests the adapter, not a product solver.
constexpr double kExtremum = 1.0 / 3.0, kInterface = 1.0 / 4.0;
constexpr double kHeatSourcePower = 2.0; // integral |f| over the unit cube
constexpr double kYoungModulus = 2.0;    // mu=1, nu=0 => E=2*mu*(1+nu)
constexpr std::size_t kFirstCells = 4, kLevels = 5;
// Fixed level-associated capacity; physical tolerances and RSS door are unchanged.
constexpr std::size_t kFinestCells = kFirstCells << (kLevels - 1);
constexpr std::size_t kScheduleCells = kFinestCells * kFinestCells * kFinestCells;
constexpr std::array<double, 4> kGaussX{
    0.06943184420297371, 0.33000947820757187, 0.6699905217924281, 0.9305681557970262};
constexpr std::array<double, 4> kGaussW{
    0.17392742256872693, 0.32607257743127307, 0.32607257743127307, 0.17392742256872693};
double heat(double x) {
    return 1.0 - (x - kExtremum) * (x - kExtremum);
}
double displacement(double x) {
    return (x - 1.0 / 3.0) * (x - 1.0 / 3.0) * (x - 2.0 / 3.0) * (x - 2.0 / 3.0);
}
double heat_slope(double x) {
    return -2.0 * (x - kExtremum);
}
double displacement_slope(double x) {
    const double a = x - 1.0 / 3.0, b = x - 2.0 / 3.0;
    return 2.0 * a * b * (a + b);
}
// Independent analytic energy-norm (flux L2) error of the discrete constant
// flux per cell; 4-point Gauss is exact for these polynomial integrands.
double energy_error(const EquilibrationSystem& s, bool elastic) {
    const std::size_t width = elastic ? 4 : 2, n = s.discrete.size() / width;
    const double h = 1.0 / static_cast<double>(n), sign = elastic ? 1.0 : -1.0;
    double e2 = 0.0;
    for (std::size_t c = 0; c < n; ++c)
        for (std::size_t q = 0; q < kGaussX.size(); ++q) {
            const double x = (static_cast<double>(c) + kGaussX[q]) * h;
            const double d =
                sign * (elastic ? displacement_slope(x) : heat_slope(x)) - s.discrete[c * width];
            e2 += h * kGaussW[q] * d * d;
        }
    return std::sqrt(e2);
}
double body(bool elastic, double x) {
    return elastic ? -(12.0 * x * x - 12.0 * x + 26.0 / 9.0) : 2.0;
}

// Test-owned Gaussian elimination, independent of the module's SPD/Schur solver.
std::vector<double> solve(Matrix a, std::vector<double> b) {
    const std::size_t n = b.size();
    for (std::size_t k = 0; k < n; ++k) {
        std::size_t pivot = k;
        for (std::size_t i = k + 1; i < n; ++i)
            if (std::abs(a(i, k)) > std::abs(a(pivot, k)))
                pivot = i;
        require(std::abs(a(pivot, k)) > std::numeric_limits<double>::epsilon(),
                "independent MMS linear system rank");
        for (std::size_t j = k; j < n; ++j)
            std::swap(a(k, j), a(pivot, j));
        std::swap(b[k], b[pivot]);
        for (std::size_t i = k + 1; i < n; ++i) {
            const double factor = a(i, k) / a(k, k);
            for (std::size_t j = k; j < n; ++j)
                a(i, j) -= factor * a(k, j);
            b[i] -= factor * b[k];
        }
    }
    std::vector<double> x(n);
    for (std::size_t i = n; i-- > 0;) {
        double rhs = b[i];
        for (std::size_t j = i + 1; j < n; ++j)
            rhs -= a(i, j) * x[j];
        x[i] = rhs / a(i, i);
    }
    return x;
}
std::vector<double> galerkin(std::size_t n, bool elastic) {
    const double h = 1.0 / static_cast<double>(n);
    const auto exact = elastic ? displacement : heat;
    Matrix stiffness(n - 1, n - 1);
    std::vector<double> rhs(n - 1);
    for (std::size_t i = 0; i < n; ++i) {
        std::array<double, 2> load{};
        for (std::size_t g = 0; g < kGaussX.size(); ++g) {
            const double t = kGaussX[g], x = (static_cast<double>(i) + t) * h;
            load[0] += h * kGaussW[g] * body(elastic, x) * (1.0 - t);
            load[1] += h * kGaussW[g] * body(elastic, x) * t;
        }
        for (std::size_t a = 0; a < 2; ++a) {
            const auto row = i + a;
            if (row == 0 || row == n)
                continue;
            rhs[row - 1] += load[a];
            for (std::size_t b = 0; b < 2; ++b) {
                const auto col = i + b;
                const double value = (a == b ? 1.0 : -1.0) / h;
                if (col == 0 || col == n)
                    rhs[row - 1] -= value * exact(col == 0 ? 0.0 : 1.0);
                else
                    stiffness(row - 1, col - 1) += value;
            }
        }
    }
    auto interior = solve(stiffness, rhs);
    std::vector<double> u{exact(0.0)};
    u.insert(u.end(), interior.begin(), interior.end());
    u.push_back(exact(1.0));
    for (std::size_t i = 0; i <= n; ++i)
        close(u[i], exact(static_cast<double>(i) * h), "MMS nodal Galerkin solution");
    return u;
}
EquilibrationSystem system(std::span<const double> u, bool elastic) {
    const std::size_t n = u.size() - 1, degree = elastic ? 3 : 1, width = degree + 1,
                      size = n * width;
    const double h = 1.0 / static_cast<double>(n), sign = elastic ? 1.0 : -1.0;
    EquilibrationSystem s{Matrix(size, size),
                          Matrix(size, size),
                          std::vector<double>(size),
                          std::vector<double>(size),
                          kEquilibriumTolerance,
                          0.0};
    std::size_t row = 0;
    for (std::size_t c = 0; c < n; ++c) {
        const double left = static_cast<double>(c) * h;
        s.discrete[c * width] = sign * (u[c + 1] - u[c]) / h;
        for (std::size_t i = 0; i < width; ++i)
            for (std::size_t j = 0; j < width; ++j)
                s.metric(c * width + i, c * width + j) = h / static_cast<double>(i + j + 1);
        const std::array<double, 3> derivative =
            elastic ? std::array<double, 3>{12.0 * left * left - 12.0 * left + 26.0 / 9.0,
                                            (24.0 * left - 12.0) * h,
                                            12.0 * h * h}
                    : std::array<double, 3>{2.0, 0.0, 0.0};
        for (std::size_t i = 0; i < degree; ++i) {
            s.constraints(row, c * width + i + 1) = static_cast<double>(i + 1) / h;
            s.loads[row++] = derivative[i];
        }
    }
    for (std::size_t c = 1; c < n; ++c) {
        for (std::size_t i = 0; i < width; ++i)
            s.constraints(row, (c - 1) * width + i) = 1.0;
        s.constraints(row, c * width) = -1.0;
        ++row;
    }
    // The Dirichlet constitutive mean fixes the integration constant, without
    // using an exact flux value: integral q = +/- (u_D(1)-u_D(0)).
    for (std::size_t c = 0; c < n; ++c)
        for (std::size_t i = 0; i < width; ++i)
            s.constraints(row, c * width + i) = h / static_cast<double>(i + 1);
    s.loads[row] = sign * (u.back() - u.front());
    return s;
}
std::vector<double> integral_weights(std::size_t n, std::size_t degree, double location) {
    std::vector<double> w(n * (degree + 1));
    const double h = 1.0 / static_cast<double>(n);
    for (std::size_t c = 0; c < n; ++c) {
        const double t = std::clamp(location / h - static_cast<double>(c), 0.0, 1.0);
        for (std::size_t i = 0; i <= degree; ++i)
            w[c * (degree + 1) + i] =
                -h * std::pow(t, static_cast<double>(i + 1)) / static_cast<double>(i + 1);
    }
    return w;
}
double at(std::span<const double> u, double x) {
    const std::size_t n = u.size() - 1;
    const double position = x * static_cast<double>(n);
    const auto i = std::min(static_cast<std::size_t>(position), n - 1);
    const double t = position - static_cast<double>(i);
    return (1.0 - t) * u[i] + t * u[i + 1];
}
struct Estimates {
    double q{}, error{}, eq{}, dual{};
};
Estimates estimate(const EquilibrationSystem& s,
                   const Reconstruction& recon,
                   std::span<const double> weights,
                   double offset,
                   double q,
                   double exact) {
    // Mixed strong-form adjoint B^T z=w on the polynomial enriched space.
    // Retain all algebraic residuals; no Galerkin-orthogonality assumption.
    Matrix transpose(s.constraints.cols, s.constraints.rows);
    for (std::size_t i = 0; i < transpose.rows; ++i)
        for (std::size_t j = 0; j < transpose.cols; ++j)
            transpose(i, j) = s.constraints(j, i);
    const auto adjoint = solve(transpose, {weights.begin(), weights.end()});
    auto residual = s.loads;
    for (std::size_t i = 0; i < residual.size(); ++i)
        for (std::size_t j = 0; j < s.discrete.size(); ++j)
            residual[i] -= s.constraints(i, j) * s.discrete[j];
    const auto dual = dwr(residual, adjoint, offset, 0.0);
    const auto eq = equilibrated_goal(s, recon, weights, 0.0, offset, 0.0);
    require(dual && eq, "both QoI estimator families available");
    const double true_error = std::abs(exact - q);
    require(true_error > 0.0, "MMS must have a nonzero independent true error");
    close(eq.value->eta, true_error, "equilibrated estimator vs independent analytic QoI");
    close(dual.value->eta, true_error, "DWR vs independent analytic QoI");
    return {q, true_error, eq.value->eta, dual.value->eta};
}
int main() {
    try {
        auto created = Background::create({}, axis_plane_cut(0, kInterface), kScheduleCells);
        require(static_cast<bool>(created), "MMS background");
        auto mesh = *created.value;
        // Start from four cells per axis (64 background volumes).
        for (unsigned step = 0; step < 2; ++step) {
            std::vector<Request> requests;
            for (const auto& c : mesh.leaves())
                requests.push_back({c.id, Split::Octree});
            require(static_cast<bool>(mesh.refine(requests, axis_plane_cut(0, kInterface))),
                    "initial background");
        }
        StopInput input;
        input.characteristic = characteristic();
        input.characteristic.absolute_source_power = kHeatSourcePower;
        input.characteristic.min_interface_young = kYoungModulus;
        input.tol_rel = {kHeatTolerance, kWarpageTolerance, kTractionTolerance};
        std::cout << std::setprecision(17)
                  << "inputs T_ref=0 P=" << *input.characteristic.absolute_source_power
                  << " k_min=" << *input.characteristic.min_conductivity
                  << " L_xy=" << *input.characteristic.in_plane_length
                  << " delta_alpha=" << *input.characteristic.expansion_contrast
                  << " E_min=" << *input.characteristic.min_interface_young
                  << " interface_area=" << *input.characteristic.interface_area << '\n';
        input.gci_policy.fill(gci_policy());
        input.effectivity_policy = effectivity_policy();
        for (auto& evidence : input.effectivity)
            evidence.origin = ReferenceOrigin::Manufactured;
        StopReport report;
        for (std::size_t level = 0; level < kLevels; ++level) {
            const std::size_t n = kFirstCells << level;
            const auto t = galerkin(n, false), u = galerkin(n, true);
            auto thermal = system(t, false), mechanical = system(u, true);
            const auto flux = equilibrated_heat(thermal), stress = equilibrated_stress(mechanical);
            if (!flux || !stress)
                std::cerr << "heat reconstruction: " << flux.error
                          << "; stress reconstruction: " << stress.error << '\n';
            require(flux && stress, "manufactured admissible flux and symmetric stress");
            const double tmax = *std::max_element(t.begin(), t.end()),
                         umin = *std::min_element(u.begin(), u.end());
            const auto tw = integral_weights(n, 1, kExtremum),
                       ww = integral_weights(n, 3, kExtremum);
            // g is reflection-symmetric; least-squares plane removal subtracts
            // a constant, so its peak-to-valley equals this raw PV exactly.
            const auto temp =
                estimate(thermal, *flux.value, tw, at(t, kExtremum) - tmax, tmax, 1.0);
            const auto warp = estimate(mechanical,
                                       *stress.value,
                                       ww,
                                       umin - at(u, kExtremum),
                                       displacement(0.0) - umin,
                                       4.0 / 81.0);
            std::vector<double> traction_weights(mechanical.discrete.size());
            const std::size_t face = n / 4;
            for (std::size_t i = 0; i < 4; ++i)
                traction_weights[(face - 1) * 4 + i] = -0.5;
            traction_weights[face * 4] = -0.5;
            const double traction = -0.5 * static_cast<double>(n) * (u[face + 1] - u[face - 1]);
            // Unit interface area: ||t||_L2 = |g'(1/4)| = 5/144.
            const auto tr =
                estimate(mechanical, *stress.value, traction_weights, 0.0, traction, 5.0 / 144.0);
            const std::array<Estimates, 3> goals{temp, warp, tr};
            LevelRecord record;
            record.peak_rss_mib = process_peak_rss_mib().value;
            require(record.peak_rss_mib.has_value(), "must measure peak RSS");
            const std::array<std::array<double, 2>, 3> energy{
                std::array<double, 2>{energy_error(thermal, false), flux.value->energy_bound},
                std::array<double, 2>{energy_error(mechanical, true), stress.value->energy_bound},
                std::array<double, 2>{energy_error(mechanical, true), stress.value->energy_bound}};
            for (std::size_t i = 0; i < goals.size(); ++i) {
                record.qoi[i] = goals[i].q;
                // Heat counts all background volumes. Elasticity counts the
                // n-1 free coefficients of this invariant anti-plane subspace.
                record.counts[i] = i == 0 ? mesh.leaves().size() : n - 1;
                // The extruded heat solve also has n-1 free algebraic coefficients.
                // CV counts drive h; the unchanged unknown budget bounds the actual solve.
                require(n - 1 < kUnknownBudget, "modest MMS unknown count");
                input.equilibrated_eta[i] = goals[i].eq;
                input.dwr_eta[i] = goals[i].dual;
                input.effectivity[i].levels.push_back(
                    {goals[i].error, goals[i].eq, goals[i].dual, energy[i][0], energy[i][1]});
            }
            input.history.push_back(record);
            report = check_stop(input);
            const auto scales = qoi_scales(record.qoi, input.characteristic);
            require(static_cast<bool>(scales), "case-derived scales");
            std::cout << "level=" << level << " cells=" << mesh.leaves().size()
                      << " free_u=" << n - 1 << " rss_MiB=" << *record.peak_rss_mib;
            for (std::size_t i = 0; i < 3; ++i)
                std::cout << " Q" << i << "=" << goals[i].q << " scale=" << (*scales.value)[i]
                          << " e_true=" << goals[i].error << " Ieq=" << goals[i].eq / goals[i].error
                          << " Idwr=" << goals[i].dual / goals[i].error;
            std::cout << " stop=" << report.converged << " reason=" << report.reason << '\n';
            if (level + 1 < kLevels) {
                // theta=1 is fixed BEFORE running: uniform bulk refinement
                // keeps this analytic check independent of mesh-phase choices.
                std::vector<double> indicators(mesh.leaves().size(),
                                               flux.value->energy_bound * flux.value->energy_bound /
                                                   static_cast<double>(mesh.leaves().size()));
                const auto marked = doerfler(indicators, kDoerflerTheta);
                require(marked && !marked.value->empty(), "estimator-driven Dorfler marking");
                std::vector<Request> requests;
                for (const auto i : *marked.value)
                    requests.push_back({mesh.leaves()[i].id, Split::Octree});
                require(static_cast<bool>(mesh.refine(requests, axis_plane_cut(0, kInterface))) &&
                            mesh.balanced(),
                        "refine balance recut transfer cycle");
            }
        }
        require(report.converged, "all manufactured QoIs must pass both estimators and GCI");
        for (std::size_t i = 0; i < kQoiCount; ++i) {
            const auto& door = report.doors[i];
            std::cout << "door=" << i << " rho_eq=" << door.equilibrated_rho
                      << " rho_dwr=" << door.dwr_rho << " GCI=" << door.gci_value
                      << " p_obs=" << door.observed_order << " Fs=" << door.safety_factor << '\n';
        }
        input.tol_rel[0].reset();
        require(!check_stop(input).converged,
                "manufactured case with omitted threshold must fail closed");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
