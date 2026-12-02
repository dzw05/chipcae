#pragma once
#include "chipcae/adapt/cutcell/quadratic_state.hpp"
namespace chipcae::adapt::cutcell::detail {
struct CoupledGoalSplit {
    std::vector<double> thermal, mechanical;
    double eta_thermal{}, eta_mechanical{};
};
Result<std::array<CoupledGoalSplit, kQoiCount>> coupled_goal_split(const Mesh&,
                                                                   const HeatProblem&,
                                                                   const k2::Problem&,
                                                                   const Solution& heat,
                                                                   const k2::Solution& mechanics,
                                                                   const QoiValues&);
// Exact transpose of the affine-temperature enhanced-VEM load; full heat DOFs.
Result<std::vector<double>> thermal_goal_load(const Mesh&,
                                              const k2::Problem&,
                                              const Solution& heat,
                                              const k2::Solution& mechanical_dual,
                                              const QoiValues&,
                                              std::size_t goal);
} // namespace chipcae::adapt::cutcell::detail
