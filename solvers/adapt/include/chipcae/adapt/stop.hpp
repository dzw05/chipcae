#pragma once
#include "chipcae/adapt/estimators.hpp"

#include <array>
#include <cstdint>

namespace chipcae::adapt {
inline constexpr std::size_t kQoiCount = 3;
enum class Qoi : std::size_t { TemperatureRise, WarpagePv, TractionL2 };
// No default physical scales or tolerances: all must come from case inputs.
struct CharacteristicInput {
    std::optional<double> absolute_source_power, min_conductivity, in_plane_length;
    std::optional<double> max_dirichlet_rise;
    std::optional<double> expansion_contrast, min_interface_young, interface_area;
};
Result<std::array<double, kQoiCount>> qoi_scales(const std::array<double, kQoiCount>&,
                                                 const CharacteristicInput&);
struct GciPolicy {
    std::optional<double> theoretical_order, order_neighborhood;
    std::optional<double> root_relative_tolerance, maximum_observed_order;
};
struct GciResult {
    double value{}, observed_order{}, safety_factor{};
    bool order_observed{};
    // Oscillatory convergence in the window (Zhiwei 2026-12-02 11:38, Stern,
    // Wilson, Coleman & Paterson 2001): value = U/|Q_fine|, U = (max-min)/2.
    bool oscillatory{};
};
// Counts are control volumes (heat) / free DOFs (mechanics), h=N^(-1/3).
// Counts must strictly increase over the FULL history. QoI monotonicity,
// observed order and GCI use only the finest three levels (Zhiwei 2026-12-02
// 11:10); an oscillating, plateaued, or irregular (non-positive / undefined
// p_obs) window returns the Stern et al. (2001) uncertainty U/|Q| instead
// (Zhiwei 2026-12-02 11:38; architect 13:03, not a new gate).
inline constexpr std::size_t kStopWindowLevels = 3;
// Unequal-ratio order solves (hc^p-hm^p)/(hm^p-hf^p)=delta_c/delta_f.
Result<GciResult> gci(std::span<const double> values,
                      std::span<const std::size_t> counts,
                      double scale,
                      const GciPolicy&);

enum class ReferenceOrigin { Unspecified, Manufactured, Analytic };
// Zhiwei 2026-12-02 11:10: the [1,3] band gates ENERGY-norm effectivity
// energy_eta / energy_true_error; the stop uses DWR (dwr_eta / true_error in its
// band); the goal product bound equilibrated_eta is REPORT-ONLY. Energy evidence
// needs an independent true error, so it is gated on MMS/analytic tests only.
// equilibrated_eta is report-only and not validated.
struct EffectivitySample {
    double true_error{}, equilibrated_eta{}, dwr_eta{};
    double energy_true_error{}, energy_eta{};
};
struct EffectivityEvidence {
    ReferenceOrigin origin{};
    std::vector<EffectivitySample> levels;
};
// Callers MUST explicitly set the bands: energy-norm [1,3] and DWR [0.5,2], and
// a roundoff allowance for trend comparison. Band checks use the finest three
// evidence levels (Zhiwei 2026-12-02 11:38). If every I_dwr in that window
// already lies inside the declared DWR band, the approach-to-one trend check
// passes (architect 2026-12-02 12:24, implementing 11:38; oscillation around
// 1 is not a deteriorating estimator). equilibrated_lower/upper are the
// pre-11:10 names of the energy band, kept for compatibility; energy_lower/
// upper take precedence when set.
struct EffectivityPolicy {
    std::optional<double> equilibrated_lower, equilibrated_upper, dwr_lower, dwr_upper;
    std::optional<double> trend_roundoff;
    std::optional<double> energy_lower, energy_upper;
};
Result<bool> verify_effectivity(const EffectivityEvidence&, const EffectivityPolicy&);
struct LevelRecord {
    std::array<double, kQoiCount> qoi{};
    std::array<std::size_t, kQoiCount> counts{};
    std::optional<std::uint64_t> peak_rss_mib;
};
struct StopInput {
    std::vector<LevelRecord> history;
    CharacteristicInput characteristic;
    std::array<std::optional<double>, kQoiCount> tol_rel;
    // equilibrated_eta: goal product bound, report-only and optional.
    std::array<std::optional<double>, kQoiCount> equilibrated_eta, dwr_eta;
    std::array<GciPolicy, kQoiCount> gci_policy;
    std::array<EffectivityEvidence, kQoiCount> effectivity;
    EffectivityPolicy effectivity_policy;
};
struct Door {
    double scale{}, equilibrated_rho{}, dwr_rho{}, gci_value{}, observed_order{}, safety_factor{};
    bool passed{};
};
struct StopReport {
    bool converged{}, terminal_failure{};
    std::array<Door, kQoiCount> doors{};
    std::string reason;
};
inline constexpr std::uint64_t kMaximumPeakRssMiB = 15360;
StopReport check_stop(const StopInput&);
Result<std::uint64_t> process_peak_rss_mib();
} // namespace chipcae::adapt
