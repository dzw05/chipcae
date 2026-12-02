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
    std::vector<double> interface_area;         // retained measure, shared with both adjoint chains
    Vec3 interface_force{}, interface_moment{}; // full interface diagnostics only
    std::array<std::vector<double>, kQoiCount> derivative; // full nodal loads, regularised extrema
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
