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
};
// Counts are control volumes (heat) / free DOFs (mechanics), h=N^(-1/3).
// Unequal-ratio order solves (hc^p-hm^p)/(hm^p-hf^p)=delta_c/delta_f.
Result<GciResult> gci(std::span<const double> values,
                      std::span<const std::size_t> counts,
                      double scale,
                      const GciPolicy&);

enum class ReferenceOrigin { Unspecified, Manufactured, Analytic };
struct EffectivitySample {
    double true_error{}, equilibrated_eta{}, dwr_eta{};
};
struct EffectivityEvidence {
    ReferenceOrigin origin{};
    std::vector<EffectivitySample> levels;
};
// Suggested, pending final I_eff confirmation. Callers MUST explicitly set the
// suggested bands [1,3] / [0.5,2], and a roundoff allowance for trend comparison.
struct EffectivityPolicy {
    std::optional<double> equilibrated_lower, equilibrated_upper, dwr_lower, dwr_upper;
    std::optional<double> trend_roundoff;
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
