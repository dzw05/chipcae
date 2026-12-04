#pragma once
#include "chipcae/adapt/cutcell/traction.hpp"
#include "chipcae/adapt/cutcell/vem1.hpp"
#include "chipcae/adapt/stop.hpp"
namespace chipcae::adapt::cutcell {
struct BalanceReport {
    std::vector<Vec3> face_flux; // integrated, normal out of face.owners[0]
    std::vector<double> cell_squared;
    double maximum_relative_residual{}, maximum_moment_defect{};
    double energy_estimate{};
};
Result<BalanceReport> heat_balance(const Mesh&, const HeatProblem&, const Solution&);
Result<BalanceReport> mechanics_balance(const Mesh&, const MechanicsProblem&, const Solution&);
struct QoiValues {
    std::array<double, kQoiCount> value{};
    std::vector<double> interface_area; // retained measure, shared with both adjoint chains
    std::vector<Vec3> interface_traction_integral; // retained k2 first moment for thermal chain
    std::vector<std::array<Vec3, 3>> interface_traction_x_integral;
    Vec3 interface_force{}, interface_moment{}; // full interface diagnostics only
    Vec3 top_plane{};                           // coefficients in (1, normalised x, normalised y)
    std::array<std::size_t, 2> warp_vertices{}; // current top maximum, minimum
    std::array<double, 2> warp_extrema{};       // plane-removed displacements
    std::array<std::vector<double>, kQoiCount>
        derivative; // full nodal loads; exact current-extrema PV subgradient
};
Result<QoiValues> quantities(const Mesh&,
                             const HeatProblem&,
                             const MechanicsProblem&,
                             const Solution& heat,
                             const Solution& mechanics,
                             double reference_temperature,
                             const TractionRestriction* = nullptr);
std::vector<double> regularised_point_load(const Mesh&,
                                           std::size_t vertex,
                                           std::size_t components,
                                           std::size_t component,
                                           bool top_surface = false);
Result<GoalEstimate>
heat_goal_estimate(const Mesh&, const HeatProblem&, const Solution&, std::span<const double> load);
struct EnrichedHeatGoal {
    GoalEstimate estimate;
    std::size_t fine_cells{}, fine_free_dofs{};
    double weight_norm{}, residual_pairing{}, coarse_consistency{}, transfer_correction{},
        data_oscillation{};
};
// Two-level DWR for the actual nodal maximum, including moving-argmax and
// nonnested-transfer corrections. No reference field or fitted effectivity factor.
Result<EnrichedHeatGoal> enriched_heat_max(const Mesh&, const HeatProblem&, const Solution&);
struct DwrReport {
    std::array<GoalEstimate, kQoiCount> goal;
};
Result<DwrReport> goal_estimates(const Mesh&,
                                 const HeatProblem&,
                                 const MechanicsProblem&,
                                 const Solution& heat,
                                 const Solution& mechanics,
                                 const QoiValues&);
} // namespace chipcae::adapt::cutcell
