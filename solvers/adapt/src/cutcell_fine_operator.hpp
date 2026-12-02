#pragma once
#include "chipcae/adapt/cutcell/vem2.hpp"

namespace chipcae::adapt::cutcell::k2::detail {
enum class FineOperator { Assembled, CellPacked };
Result<Solution> solve_mechanics_with(const Mesh&,
                                      const Problem&,
                                      FineOperator,
                                      std::span<const double> initial = {});
Result<std::vector<double>> apply_cell_packed(const System&, std::span<const double> x);
} // namespace chipcae::adapt::cutcell::k2::detail
