// Test-only worker seam: retain the real fork, solve and exchange, then corrupt
// a returned Ax. The production CLI and comparison/review paths stay unchanged.
#define isolated original_isolated
#include "../src/worker.cpp"
#undef isolated

namespace chipcae::screen_compare::v1 {
Row isolated(const RunPlanV1& plan, std::string_view mode, const std::filesystem::path& scratch) {
    auto row = original_isolated(plan, mode, scratch);
    if (mode == "stencil")
        for (auto& value : row.ax_W.at(0))
            value *= 1.5;
    return row;
}
} // namespace chipcae::screen_compare::v1
