#include "cutcell_fine_operator.hpp"
namespace chipcae::adapt::cutcell::k2::detail {
Result<Solution> solve_mechanics_with(const Mesh& mesh,
                                      const Problem& problem,
                                      FineOperator mode,
                                      std::span<const double> initial) {
    if (mode == FineOperator::Assembled)
        return solve_mechanics(mesh, problem, initial);
    return {std::nullopt, "CellPacked fine operator not implemented"};
}
Result<std::vector<double>> apply_cell_packed(const System&, std::span<const double>) {
    return {std::nullopt, "CellPacked fine operator not implemented"};
}
} // namespace chipcae::adapt::cutcell::k2::detail
