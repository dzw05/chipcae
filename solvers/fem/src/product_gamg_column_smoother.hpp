#pragma once

#include "chipcae/solvers/fem/product_thermoelastic.hpp"

#include <map>
#include <petscksp.h>

namespace chipcae::solvers::fem::product::internal {
// Test-first placeholders. No product code calls these functions yet.
struct ColumnPartition {
    std::vector<IS> blocks;
    std::size_t split_columns{};
};

// Borrowed from the finest PC for the lifetime of the observer callback.
inline const ColumnPartition* column_partition(PC) {
    return nullptr;
}

inline ColumnPartition group_columns(std::span<const Point>,
                                     std::span<const std::size_t>,
                                     const std::map<std::size_t, std::vector<std::size_t>>&,
                                     PetscInt,
                                     PetscInt) {
    return {};
}

// true = configured, false = inapplicable, Error = setup failed.
inline mesh::Expected<bool> configure_finest_column_pc(PC, ColumnPartition) {
    return mesh::Error{"vem/solver", "column PC not implemented"};
}
} // namespace chipcae::solvers::fem::product::internal
