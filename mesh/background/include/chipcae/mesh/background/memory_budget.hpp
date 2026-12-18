#pragma once

#include "chipcae/schema/stack.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace chipcae::mesh {
struct MemoryBudgetModel {
    double base_bytes;
    double bytes_per_cell;
    double safety;
    Index floor = 50000;
};
const MemoryBudgetModel& default_memory_budget_model();
std::optional<std::uint64_t> available_memory_bytes();
Expected<Index> derive_cell_budget(std::uint64_t available_bytes, const MemoryBudgetModel&);
struct ResolvedCellBudget {
    Index value;
    std::string source;
    std::optional<std::uint64_t> available_bytes;
};
Expected<ResolvedCellBudget> resolve_cell_budget(std::optional<Index> explicit_budget,
                                                 bool thickness_levels);
} // namespace chipcae::mesh
