#include "chipcae/adapt/stop.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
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
    if (!finite(q) || q[1] < 0.0 || q[2] < 0.0 || !nonnegative(c.absolute_source_power) ||
        !positive(c.min_conductivity) || !positive(c.in_plane_length) ||
        !nonnegative(c.expansion_contrast) || !positive(c.min_interface_young) ||
        !positive(c.interface_area))
        return fail<std::array<double, kQoiCount>>(
            "missing/nonphysical characteristic scale input");
    double thermal = *c.absolute_source_power / (*c.min_conductivity * *c.in_plane_length);
    if (!(*c.absolute_source_power > 0.0)) {
        if (!nonnegative(c.max_dirichlet_rise))
            return fail<std::array<double, kQoiCount>>("zero-source case requires Dirichlet rise");
        thermal = *c.max_dirichlet_rise;
    }
    std::array<double, kQoiCount> scales;
    // Temperature may use max(|computed ΔT|, case thermal). Warpage and traction
    // characteristic lengths must use the case-derived thermal scale only; a
    // mis-computed ΔT must not inflate or shrink those doors.
    scales[0] = std::max(std::abs(q[0]), thermal);
    scales[1] = std::max(q[1], *c.expansion_contrast * thermal * *c.in_plane_length);
    scales[2] = std::max(q[2],
                         *c.min_interface_young * *c.expansion_contrast * thermal *
                             std::sqrt(*c.interface_area));
    if (!finite(scales) ||
        std::any_of(scales.begin(), scales.end(), [](double v) { return !(v > 0.0); }))
        return fail<std::array<double, kQoiCount>>("zero or nonfinite QoI scale");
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
    // Zhiwei 2026-12-02 11:10: monotonicity is checked on the finest three
    // levels only (both differences of the observed-order triple).
    const std::size_t first = q.size() > kStopWindowLevels ? q.size() - kStopWindowLevels : 0;
    bool oscillating = false;
    for (std::size_t i = first + 1; i < q.size(); ++i) {
        const long double current = static_cast<long double>(q[i]) - q[i - 1];
        if (!(std::abs(current) > 0))
            return fail<GciResult>("stagnation has no positive observed order");
        if (i > first + 1) {
            const long double previous = static_cast<long double>(q[i - 1]) - q[i - 2];
            if ((current > 0) != (previous > 0))
                oscillating = true;
        }
    }
    if (oscillating) {
        // Zhiwei 2026-12-02 11:38: oscillatory convergence per Stern, Wilson,
        // Coleman & Paterson (2001): U = (max - min) / 2 over the window, and
        // the door compares U/|Q_fine| with the QoI tolerance.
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
    }
    const std::size_t last = q.size() - 1;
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
            return fail<GciResult>("non-positive observed order");
        const auto log_ratio = [&](long double order) {
            return order * log_rf + std::log(std::expm1(order * log_rc)) -
                   std::log(std::expm1(order * log_rf));
        };
        long double lower = 0, upper = *policy.maximum_observed_order;
        if (!std::isfinite(log_ratio(upper)) || log_ratio(upper) < target)
            return fail<GciResult>("observed order outside declared root range");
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
            return fail<GciResult>("observed order root did not converge");
        if (std::abs(p - *policy.theoretical_order) <= *policy.order_neighborhood)
            fs = kObservedSafetyFactor;
    }
    const long double denominator = scale * std::expm1(p * log_rf);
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
    double previous_distance = std::numeric_limits<double>::infinity();
    double first_distance = std::numeric_limits<double>::infinity();
    const std::size_t first =
        evidence.levels.size() > kStopWindowLevels ? evidence.levels.size() - kStopWindowLevels : 0;
    // Zhiwei 2026-12-02 11:38: band and trend checks use the finest three
    // evidence levels only.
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
        const double distance = std::abs(dual - 1.0);
        if (!std::isfinite(first_distance))
            first_distance = distance;
        if (distance > previous_distance + *p.trend_roundoff)
            return fail<bool>("DWR effectivity is moving away from one");
        previous_distance = distance;
    }
    if (previous_distance > *p.trend_roundoff &&
        !(previous_distance + *p.trend_roundoff < first_distance))
        return fail<bool>("DWR effectivity has not approached one");
    return {true, {}};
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
        const auto evidence = verify_effectivity(input.effectivity[i], input.effectivity_policy);
        if (!evidence) {
            report.reason = evidence.error;
            return report;
        }
        std::vector<double> values;
        std::vector<std::size_t> counts;
        for (const auto& level : input.history) {
            values.push_back(level.qoi[i]);
            counts.push_back(level.counts[i]);
        }
        const auto cross_check = gci(values, counts, (*scales.value)[i], input.gci_policy[i]);
        if (!cross_check) {
            report.reason = cross_check.error;
            return report;
        }
        auto& door = report.doors[i];
        door.scale = (*scales.value)[i];
        door.equilibrated_rho = nonnegative(input.equilibrated_eta[i])
                                    ? *input.equilibrated_eta[i] / door.scale
                                    : std::numeric_limits<double>::quiet_NaN();
        door.dwr_rho = *input.dwr_eta[i] / door.scale;
        door.gci_value = cross_check.value->value;
        door.observed_order = cross_check.value->observed_order;
        door.safety_factor = cross_check.value->safety_factor;
        // The stop uses DWR; the goal product bound is reported (rho_eq) only.
        door.passed = std::isfinite(door.dwr_rho) && door.dwr_rho <= *input.tol_rel[i] &&
                      door.gci_value <= *input.tol_rel[i];
        all_passed = all_passed && door.passed;
    }
    report.converged = all_passed;
    report.reason = all_passed ? "all three QoIs passed DWR, energy/DWR effectivity and GCI"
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
