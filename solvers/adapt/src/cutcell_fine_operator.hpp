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

// All storage and callbacks are private implementation details. The existing
// shared vertex-space owner anchors this data without changing public System.
namespace chipcae::adapt::cutcell::k2::detail {
struct PackedCell {
    std::vector<std::size_t> indices;
    std::vector<double> upper;
    Matrix energy; // only the on-demand variant retains the polynomial Gram
};
struct PackedData {
    std::vector<PackedCell> cells;
    bool recompute{};
};
void attach_packed(System&, std::shared_ptr<PackedData>);
std::shared_ptr<const PackedData> packed_data(const System&);
Matrix cell_stiffness(const CellOperator&, const Matrix& energy, double& scale);
Result<Solution>
solve_mechanics_recomputed(const Mesh&, const Problem&, std::span<const double> initial = {});
Result<cutcell::Solution> mechanics_state_with(const Mesh&,
                                               const MechanicsProblem&,
                                               FineOperator,
                                               std::span<const double> initial = {},
                                               bool recompute = false);
struct FineAction {
    std::vector<double> diagonal, scaled_l1;
    CsrMatrix vertex_matrix;
    std::size_t local_entries{};
    std::function<std::vector<double>(std::span<const double>)> multiply;
    std::function<std::vector<long double>(std::span<const long double>)> multiply_extended;
};
FineAction fine_action(const System&);
Result<AmgSolve> amg_cg_cell(const System&,
                             std::span<const double> rhs,
                             std::span<const double> initial = {},
                             double tolerance = 2e-13);
} // namespace chipcae::adapt::cutcell::k2::detail
