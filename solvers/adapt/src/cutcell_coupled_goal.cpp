#include "cutcell_coupled_goal.hpp"
namespace chipcae::adapt::cutcell::detail {
Result<std::array<CoupledGoalSplit, kQoiCount>> coupled_goal_split(
    const Mesh&, const HeatProblem&, const k2::Problem&, const Solution&,
    const k2::Solution&, const QoiValues&) {
    return {std::nullopt, "coupled channel split not implemented"};
}
Result<std::vector<double>> thermal_goal_load(
    const Mesh&, const k2::Problem&, const Solution&,
    const k2::Solution&, const QoiValues&, std::size_t) {
    return {std::nullopt, "auditable thermal transpose not implemented"};
}
}
