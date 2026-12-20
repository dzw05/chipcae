// Link-only placeholders for the test-first pass. Replace this target source
// with the actual planner in the implementation pass.
#include <chipcae/mesh/screen_axes/v1/mesh_plan.hpp>
#include <limits>

namespace chipcae::mesh::screen_axes::v1 {
Result<MeshPlan> plan_mesh(const MeshInput&, const AxisSeed&, Limits) {
    return Error{"UNIMPLEMENTED", "plan_mesh", "", ""};
}
Result<std::int64_t> checked_cells(Shape, Limits) {
    return Error{"UNIMPLEMENTED", "checked_cells", "", ""};
}
Result<std::size_t> checked_bytes(std::uint64_t, std::uint64_t) {
    return Error{"UNIMPLEMENTED", "checked_bytes", "", ""};
}
std::optional<std::int64_t> cell_id(Shape, Cell) {
    return {};
}
std::optional<Cell> coordinates(Shape, std::int64_t) {
    return {};
}
std::optional<std::int64_t> cv_dof(Shape, std::int64_t) {
    return {};
}
std::optional<std::int64_t> dof_cv(Shape, std::int64_t) {
    return {};
}
std::optional<std::int64_t> neighbour(Shape, std::int64_t, std::size_t, int) {
    return {};
}
void visit_cells(const MeshPlan&, const std::function<void(const CellOwner&)>&) {}
Intersection intersect(Box, Box) {
    return {std::numeric_limits<double>::quiet_NaN(), {}};
}
} // namespace chipcae::mesh::screen_axes::v1
