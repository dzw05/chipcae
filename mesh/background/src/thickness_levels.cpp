#include "chipcae/mesh/background/thickness_levels.hpp"

namespace chipcae::mesh {
// Compile-only stubs for the test-first acceptance commit. No feature logic yet.
Expected<ThicknessLevelPlan> plan_thickness_levels(const StackModel&, const GridOptions&, Local) {
    return Error{"thickness_levels", "not implemented (test-first stub)"};
}
Expected<ThicknessSequenceReport> for_each_thickness_level(const StackModel&,
                                                           const GridOptions&,
                                                           Local,
                                                           const ThicknessLevelVisitor&) {
    return Error{"thickness_levels", "not implemented (test-first stub)"};
}
Expected<ThicknessSequenceReport> for_each_thickness_level(
    const StackModel&, const GridOptions&, Local, const Polyset&, const ThicknessLevelVisitor&) {
    return Error{"thickness_levels", "not implemented (test-first stub)"};
}
} // namespace chipcae::mesh
