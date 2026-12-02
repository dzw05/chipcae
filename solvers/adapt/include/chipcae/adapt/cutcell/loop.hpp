#pragma once
#include "chipcae/adapt/cutcell/indicators.hpp"
namespace chipcae::adapt::cutcell {
struct LoopOptions {
    std::size_t maximum_levels{};
    double reference_temperature{};
    CharacteristicInput characteristic;
    std::optional<TractionRestriction> traction_restriction;
    std::array<std::optional<double>, kQoiCount> tolerances;
    std::array<GciPolicy, kQoiCount> gci_policy;
};
struct LoopLevel {
    std::size_t level{}, leaves{}, cells{}, merged{}, isolated_small{}, heat_cvs{},
        mechanics_free_dofs{};
    std::array<double, kQoiCount> qoi{}, eta{}, rho{};
    std::array<std::optional<GciResult>, kQoiCount> gci;
    std::uint64_t peak_rss_mib{};
    double wall_seconds{}, heat_balance{}, force_balance{}, moment_defect{};
    Vec3 interface_force{}, interface_moment{};
    std::string stop_reason;
};
struct LoopReport {
    StopReport stop;
    std::vector<LoopLevel> levels;
    Mesh mesh;
    Solution heat, mechanics;
};
// Squared cell indicators are weighted by squared relative goal demand.
// Returns unique stable leaf IDs in Doerfler order; invalid data fails closed.
Result<std::vector<Request>>
goal_marking(const Mesh&, const DwrReport&, const std::array<double, kQoiCount>& demand);
// Read-only instrumentation. Marked requests are the proposed next refinement;
// terminal/converged levels are observed with no refinement requests.
using LoopObserver = std::function<void(const LoopLevel&,
                                        const Mesh&,
                                        const Solution& mechanics,
                                        const QoiValues&,
                                        std::span<const Request> marked)>;
// Takes a background copy: refinement/budget failure cannot mutate the caller's mesh.
// Progress is emitted even on a fail-closed level cap, budget or solver failure.
Result<LoopReport> run_loop(Background,
                            const Geometry&,
                            const HeatProblem&,
                            MechanicsProblem,
                            const LoopOptions&,
                            const std::function<void(const LoopLevel&)>& progress = {},
                            const LoopObserver& observer = {});
} // namespace chipcae::adapt::cutcell
