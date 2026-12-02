#pragma once
#include "chipcae/adapt/estimators.hpp"

#include <array>
#include <cstdint>

namespace chipcae::adapt {
inline constexpr std::size_t kQoiCount = 3;
enum class Qoi : std::size_t { TemperatureRise, WarpagePv, TractionL2 };
// Legacy case metadata, retained for source compatibility. Zhiwei 2026-12-02
// 15:26: denominators use exactly |Q_fine|; this metadata never floors |Q|.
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
// 11:10). Solver-architect ruling §8.6 2026-12-02 17:58 (Stern et al. 2001):
// 0<R<1 uses Richardson; R<0 uses Stern half range; R>=1 fails. With zero
// tolerance 1e-14*|Q_fine|, both changes zero return 0, fine-only zero uses
// half range, coarse-only zero fails. A monotone root outside the declared
// range fails, without a Stern fallback.
inline constexpr std::size_t kStopWindowLevels = 3;
// The legacy scale argument is not used in the denominator; |values.back()|
// must be finite and nonzero (Zhiwei 2026-12-02 15:26).
// Unequal-ratio order solves (hc^p-hm^p)/(hm^p-hf^p)=delta_c/delta_f.
Result<GciResult> gci(std::span<const double> values,
                      std::span<const std::size_t> counts,
                      double scale,
                      const GciPolicy&);

enum class ReferenceOrigin { Unspecified, Manufactured, Analytic };
// Zhiwei 2026-12-02 13:45: I_E and I_dwr bands are optional MMS diagnostics
// only (energy_eta / energy_true_error and dwr_eta / true_error). They are
// never fail-closed reasons for the production stop. The stop uses only
// truth-free quantities: dwr_eta (and optionally the report-only product
// bound), rho = eta/|Q| against the existing tols 0.01/0.02/0.05, and
// GCI/Stern on the finest three levels. Do not change those tols.
// equilibrated_eta remains report-only and not validated.
struct EffectivitySample {
    double true_error{}, equilibrated_eta{}, dwr_eta{};
    double energy_true_error{}, energy_eta{};
};
struct EffectivityEvidence {
    ReferenceOrigin origin{};
    std::vector<EffectivitySample> levels;
};
// verify_effectivity remains available as an MMS diagnostic. It is not a
// production-stop gate (Zhiwei 2026-12-02 13:45). Callers may still set the
// historical [1,3] and [0.5,2] bands for reporting. equilibrated_lower/upper
// are the pre-11:10 names of the energy band; energy_lower/upper take
// precedence when set.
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
// Zhiwei 2026-12-02 18:53 (owner gate ruling): noise floor. Over the finest
// three levels, if max(|Q_m-Q_c|, |Q_f-Q_m|)/|Q_fine| < tol/kNoiseFloorDivisor
// the window counts as converged regardless of R (a GCI/Stern classification
// failure is overridden for that QoI; gci_value then holds max|eps|/|Q|). |Q_fine|=0 stays fail-closed, rho=eta/|Q|<=tol is
// still required, and grid counts must still strictly increase.
inline constexpr double kNoiseFloorDivisor = 10.0;
struct Door {
    double scale{}, equilibrated_rho{}, dwr_rho{}, gci_value{}, observed_order{}, safety_factor{};
    bool passed{};
    // window_max_change = max|eps|/|Q_fine| over the finest three levels
    // (NaN with fewer than three levels); noise_floor is true when the
    // 18:53 floor is met (sufficient for the window part of the door).
    double window_max_change{};
    bool noise_floor{};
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
