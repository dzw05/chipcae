#include "chipcae/adapt/stop.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace chipcae::adapt {
namespace {
constexpr double kEffectiveDimension = 3.0;
constexpr double kObservedSafetyFactor = 1.25; // Roache (1998), >=3 credible levels
constexpr double kConservativeSafetyFactor = 3.0;
constexpr unsigned kMaximumRootIterations = 256;
template <class T>
Result<T> fail(const char* reason) {
    return {std::nullopt, reason};
}
bool nonnegative(std::optional<double> x) {
    return x && std::isfinite(*x) && *x >= 0.0;
}
bool positive(std::optional<double> x) {
    return nonnegative(x) && *x > 0.0;
}
bool finite(std::span<const double> x) {
    return std::all_of(x.begin(), x.end(), [](double v) { return std::isfinite(v); });
}
} // namespace
Result<std::array<double, kQoiCount>> qoi_scales(const std::array<double, kQoiCount>& q,
                                                 const CharacteristicInput& c) {
    // Zhiwei 2026-12-02 15:26: every denominator is exactly |Q_fine|.
    // Retain the legacy argument for source compatibility; it cannot floor |Q|.
    (void)c;
    // Removing the characteristic floor does not relax physical norm checks.
    if (q[1] < 0 || q[2] < 0)
        return fail<std::array<double, kQoiCount>>("negative warpage or traction QoI");
    std::array<double, kQoiCount> scales;
    std::transform(q.begin(), q.end(), scales.begin(), [](double v) { return std::abs(v); });
    if (!finite(scales) ||
        std::any_of(scales.begin(), scales.end(), [](double v) { return !(v > 0.0); }))
        return fail<std::array<double, kQoiCount>>("zero or nonfinite |Q_fine| denominator");
    return {scales, {}};
}
Result<GciResult> gci(std::span<const double> q,
                      std::span<const std::size_t> n,
                      double scale,
                      const GciPolicy& policy) {
    if (q.size() < 2 || q.size() != n.size() || !finite(q) || !std::isfinite(scale) ||
        !(scale > 0.0) || !positive(policy.theoretical_order) ||
        !nonnegative(policy.order_neighborhood) || !positive(policy.root_relative_tolerance) ||
        !(*policy.root_relative_tolerance < 1.0) || !positive(policy.maximum_observed_order) ||
        *policy.maximum_observed_order < *policy.theoretical_order)
        return fail<GciResult>("missing/invalid GCI policy, scale or history");
    for (std::size_t i = 0; i < n.size(); ++i) {
        if (n[i] == 0 || (i > 0 && n[i] <= n[i - 1]))
            return fail<GciResult>("effective h must strictly decrease");
    }
    // Zhiwei 2026-12-02 15:26: the legacy scale argument is validated for
    // compatibility, but neither GCI nor Stern may use it as a denominator.
    const double fine_scale = std::abs(q.back());
    if (!(fine_scale > 0))
        return fail<GciResult>("zero or nonfinite |Q_fine| denominator");
    // Zhiwei 2026-12-02 11:10: monotonicity is checked on the finest three
    // levels only (both differences of the observed-order triple).
    const std::size_t first = q.size() > kStopWindowLevels ? q.size() - kStopWindowLevels : 0;
    auto stern = [&]() -> Result<GciResult> {
        // solver-architect ruling §8.6 2026-12-02 17:58 (Stern et al. 2001):
        // only oscillatory or zero-fine-change windows use the half range.
        const auto [lo, hi] =
            std::minmax_element(q.begin() + static_cast<std::ptrdiff_t>(first), q.end());
        const long double fine = std::abs(static_cast<long double>(q.back()));
        if (!(fine > 0))
            return fail<GciResult>("oscillatory uncertainty needs a nonzero fine QoI");
        const long double u = (static_cast<long double>(*hi) - *lo) / 2;
        const long double value = u / fine;
        if (!std::isfinite(value))
            return fail<GciResult>("invalid oscillatory uncertainty");
        GciResult r{static_cast<double>(value), 0.0, 1.0, false};
        r.oscillatory = true;
        return {r, {}};
    };
    const std::size_t last = q.size() - 1;
    const long double eps_f = static_cast<long double>(q[last]) - q[last - 1];
    const long double zero_tolerance = 1e-14L * fine_scale;
    const bool fine_zero = std::abs(eps_f) <= zero_tolerance;
    // solver-architect ruling §8.6 2026-12-02 17:58 (Stern et al. 2001).
    // Test zero changes before ratios; avoid division overflow for tiny eps_c.
    if (q.size() >= kStopWindowLevels) {
        const long double eps_c = static_cast<long double>(q[last - 1]) - q[last - 2];
        const bool coarse_zero = std::abs(eps_c) <= zero_tolerance;
        if (coarse_zero && fine_zero)
            return {GciResult{0., 0., 1., false, true}, {}};
        if (coarse_zero)
            return fail<GciResult>("divergent window (R>=1)");
        if (fine_zero || (eps_f > 0) != (eps_c > 0))
            return stern();
        if (std::abs(eps_f) >= std::abs(eps_c))
            return fail<GciResult>("divergent window (R>=1)");
    } else if (fine_zero) {
        return {GciResult{0., 0., 1., false, true}, {}};
    }
    const long double log_rf =
        std::log(static_cast<long double>(n[last]) / n[last - 1]) / kEffectiveDimension;
    long double p = *policy.theoretical_order;
    double fs = kConservativeSafetyFactor;
    const bool observed = q.size() >= 3;
    if (observed) {
        const long double log_rc =
            std::log(static_cast<long double>(n[last - 1]) / n[last - 2]) / kEffectiveDimension;
        const long double dc = std::abs(static_cast<long double>(q[last - 2]) - q[last - 1]);
        const long double df = std::abs(static_cast<long double>(q[last - 1]) - q[last]);
        const long double target = std::log(dc / df);
        // Limit p->0 is log(rc)/log(rf). A ratio at/below this limit implies
        // p_obs<=0, even when the refinement ratios differ.
        if (!(target > std::log(log_rc / log_rf)))
            return fail<GciResult>("monotone Richardson order outside declared range");
        const auto log_ratio = [&](long double order) {
            return order * log_rf + std::log(std::expm1(order * log_rc)) -
                   std::log(std::expm1(order * log_rf));
        };
        long double lower = 0, upper = *policy.maximum_observed_order;
        if (!std::isfinite(log_ratio(upper)) || log_ratio(upper) < target)
            return fail<GciResult>("monotone Richardson order outside declared range");
        bool solved = false;
        for (unsigned iteration = 0; iteration < kMaximumRootIterations; ++iteration) {
            p = (lower + upper) / 2;
            if (log_ratio(p) > target)
                upper = p;
            else
                lower = p;
            if (upper - lower <= *policy.root_relative_tolerance * p) {
                solved = true;
                break;
            }
        }
        if (!solved || !(p > 0) || !std::isfinite(p))
            return fail<GciResult>("monotone Richardson order root not found");
        if (std::abs(p - *policy.theoretical_order) <= *policy.order_neighborhood)
            fs = kObservedSafetyFactor;
    }
    const long double denominator = fine_scale * std::expm1(p * log_rf);
    const long double value =
        fs * std::abs(static_cast<long double>(q[last - 1]) - q[last]) / denominator;
    if (!(denominator > 0) || !std::isfinite(value))
        return fail<GciResult>("invalid fine-grid GCI");
    return {GciResult{static_cast<double>(value), static_cast<double>(p), fs, observed}, {}};
}
Result<bool> verify_effectivity(const EffectivityEvidence& evidence, const EffectivityPolicy& p) {
    const auto energy_lower = p.energy_lower ? p.energy_lower : p.equilibrated_lower;
    const auto energy_upper = p.energy_upper ? p.energy_upper : p.equilibrated_upper;
    if ((evidence.origin != ReferenceOrigin::Manufactured &&
         evidence.origin != ReferenceOrigin::Analytic) ||
        evidence.levels.size() < 2 || !positive(energy_lower) || *energy_lower < 1.0 ||
        !positive(energy_upper) || *energy_upper < *energy_lower || !positive(p.dwr_lower) ||
        !positive(p.dwr_upper) || *p.dwr_upper < *p.dwr_lower || !nonnegative(p.trend_roundoff) ||
        !(*p.trend_roundoff < 1.0))
        return fail<bool>("missing independent effectivity evidence or suggested bands");
    const std::size_t first =
        evidence.levels.size() > kStopWindowLevels ? evidence.levels.size() - kStopWindowLevels : 0;
    // Zhiwei 2026-12-02 11:38: band checks use the finest three evidence
    // levels only. Architect 2026-12-02 12:24 (implementation of 11:38, not a
    // new gate): once every I_dwr in the window is inside the declared DWR
    // band, the approach-to-one trend check passes.
    for (std::size_t index = first; index < evidence.levels.size(); ++index) {
        const auto& level = evidence.levels[index];
        if (!std::isfinite(level.true_error) || !(level.true_error > 0.0) ||
            !std::isfinite(level.dwr_eta) || level.dwr_eta < 0.0)
            return fail<bool>("effectivity requires a nonzero independently known true error");
        if (!std::isfinite(level.energy_true_error) || !(level.energy_true_error > 0.0) ||
            !std::isfinite(level.energy_eta) || level.energy_eta < 0.0)
            return fail<bool>("missing independent energy-norm effectivity evidence");
        // Energy-norm effectivity gates the [1,3] band; the goal product bound
        // (equilibrated_eta) is report-only (Zhiwei 2026-12-02 11:10).
        const double eq = level.energy_eta / level.energy_true_error;
        const double dual = level.dwr_eta / level.true_error;
        // Explicit caller-declared arithmetic allowance, not a changed band.
        if (!std::isfinite(eq) || !std::isfinite(dual) || eq + *p.trend_roundoff < *energy_lower ||
            eq - *p.trend_roundoff > *energy_upper || dual + *p.trend_roundoff < *p.dwr_lower ||
            dual - *p.trend_roundoff > *p.dwr_upper)
            return fail<bool>("effectivity outside declared suggested bands");
    }
    return {true, {}};
}
// Zhiwei 2026-12-02 18:53 (owner gate ruling): returns
// {max|eps|/|Q_fine| over the finest three levels, below tol/10}. Fewer than
// three levels never meet the floor. Invalid histories and |Q_fine|=0 fail.
Result<std::pair<double, bool>> window_noise_floor(std::span<const double> q,
                                                   std::span<const std::size_t> n,
                                                   double tol) {
    if (q.empty() || q.size() != n.size() || !finite(q) || !std::isfinite(tol) || !(tol > 0))
        return fail<std::pair<double, bool>>("missing/invalid noise-floor history");
    for (std::size_t i = 0; i < n.size(); ++i) {
        if (n[i] == 0 || (i > 0 && n[i] <= n[i - 1]))
            return fail<std::pair<double, bool>>("effective h must strictly decrease");
    }
    const long double fine = std::abs(static_cast<long double>(q.back()));
    if (!(fine > 0))
        return fail<std::pair<double, bool>>("zero or nonfinite |Q_fine| denominator");
    if (q.size() < kStopWindowLevels)
        return {std::pair<double, bool>{std::numeric_limits<double>::quiet_NaN(), false}, {}};
    const std::size_t last = q.size() - 1;
    const long double eps_f = std::abs(static_cast<long double>(q[last]) - q[last - 1]);
    const long double eps_c = std::abs(static_cast<long double>(q[last - 1]) - q[last - 2]);
    const long double ratio = std::max(eps_f, eps_c) / fine;
    if (!std::isfinite(ratio))
        return fail<std::pair<double, bool>>("invalid noise-floor window change");
    return {std::pair<double, bool>{static_cast<double>(ratio),
                                    ratio < static_cast<long double>(tol) / kNoiseFloorDivisor},
            {}};
}
StopReport check_stop(const StopInput& input) {
    StopReport report;
    if (input.history.empty()) {
        report.reason = "missing refinement history";
        return report;
    }
    for (const auto& level : input.history) {
        if (!level.peak_rss_mib) {
            report.reason = "missing peak RSS measurement";
            return report;
        }
        if (*level.peak_rss_mib > kMaximumPeakRssMiB) {
            report.terminal_failure = true;
            report.reason = "peak RSS exceeds 15360 MiB; stop refinement";
            return report;
        }
    }
    const auto scales = qoi_scales(input.history.back().qoi, input.characteristic);
    if (!scales) {
        report.reason = scales.error;
        return report;
    }
    bool all_passed = true;
    for (std::size_t i = 0; i < kQoiCount; ++i) {
        if (!positive(input.tol_rel[i]) || *input.tol_rel[i] > 1.0 ||
            !nonnegative(input.dwr_eta[i])) {
            report.reason = "missing/invalid tol_rel or either estimator";
            return report;
        }
        // Zhiwei 2026-12-02 13:45: I_E / I_dwr bands are MMS diagnostics
        // only and are never fail-closed reasons. Production uses rho and
        // GCI/Stern alone. verify_effectivity is still called so a diagnostic
        // result exists, but a failure does not stop or reject the door.
        (void)verify_effectivity(input.effectivity[i], input.effectivity_policy);
        std::vector<double> values;
        std::vector<std::size_t> counts;
        for (const auto& level : input.history) {
            values.push_back(level.qoi[i]);
            counts.push_back(level.counts[i]);
        }
        auto& door = report.doors[i];
        door.scale = (*scales.value)[i];
        door.equilibrated_rho = nonnegative(input.equilibrated_eta[i])
                                    ? *input.equilibrated_eta[i] / door.scale
                                    : std::numeric_limits<double>::quiet_NaN();
        door.dwr_rho = *input.dwr_eta[i] / door.scale;
        // Zhiwei 2026-12-02 18:53: noise floor over the finest three levels.
        const auto floor = window_noise_floor(values, counts, *input.tol_rel[i]);
        if (!floor) {
            report.reason = floor.error;
            return report;
        }
        door.window_max_change = floor.value->first;
        door.noise_floor = floor.value->second;
        // The floor is an additional sufficient condition for the GCI/Stern
        // part of the door: a GCI/Stern classification failure (e.g. R>=1 or
        // an out-of-range root) is overridden only when the floor is met.
        const auto cross_check = gci(values, counts, (*scales.value)[i], input.gci_policy[i]);
        bool window_ok = door.noise_floor;
        if (cross_check) {
            door.gci_value = cross_check.value->value;
            door.observed_order = cross_check.value->observed_order;
            door.safety_factor = cross_check.value->safety_factor;
            window_ok = window_ok || door.gci_value <= *input.tol_rel[i];
        } else if (door.noise_floor) {
            door.gci_value = floor.value->first;
            door.observed_order = std::numeric_limits<double>::quiet_NaN();
            door.safety_factor = std::numeric_limits<double>::quiet_NaN();
        } else {
            report.reason = cross_check.error;
            return report;
        }
        // The stop uses DWR; the goal product bound is reported (rho_eq) only.
        door.passed = std::isfinite(door.dwr_rho) && door.dwr_rho <= *input.tol_rel[i] && window_ok;
        all_passed = all_passed && door.passed;
    }
    report.converged = all_passed;
    report.reason = all_passed ? "all three QoIs passed DWR rho and GCI/Stern/noise floor"
                               : "at least one dimensionless QoI door failed";
    return report;
}
Result<std::uint64_t> process_peak_rss_mib() {
#if defined(__unix__) || defined(__APPLE__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0 || usage.ru_maxrss <= 0)
        return fail<std::uint64_t>("cannot measure process peak RSS");
#ifdef __APPLE__
    constexpr std::uint64_t kRssUnitsPerMiB = 1024 * 1024;
#else
    constexpr std::uint64_t kRssUnitsPerMiB = 1024;
#endif
    const auto rss = static_cast<std::uint64_t>(usage.ru_maxrss);
    return {(rss + kRssUnitsPerMiB - 1) / kRssUnitsPerMiB, {}};
#else
    return fail<std::uint64_t>("platform must provide a peak RSS measurement");
#endif
}
} // namespace chipcae::adapt
