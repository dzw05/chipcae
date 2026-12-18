#include "chipcae/mesh/background/memory_budget.hpp"

namespace chipcae::mesh {
// TEST-FIRST compilation stubs only. No application calls these yet. The model
// is a placeholder from the fixed-model acceptance example, not measured data.
const MemoryBudgetModel& default_memory_budget_model() {
    static const MemoryBudgetModel model{200.0 * 1024 * 1024, 20.0 * 1024, 0.5};
    return model;
}
std::optional<std::uint64_t> available_memory_bytes() {
    return std::nullopt;
}
Expected<Index> derive_cell_budget(std::uint64_t, const MemoryBudgetModel& model) {
    return model.floor;
}
Expected<ResolvedCellBudget> resolve_cell_budget(std::optional<Index>, bool) {
    return ResolvedCellBudget{50000, "floor", std::nullopt};
}
} // namespace chipcae::mesh
