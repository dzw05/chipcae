#pragma once
#include "chipcae/adapt/cutcell/loop.hpp"
#include "chipcae/adapt/cutcell/vem2.hpp"

namespace chipcae::adapt::cutcell::k2::detail {
enum class FineOperator { Assembled, CellPacked };
Result<Solution> solve_mechanics_with(const Mesh&,
                                      const Problem&,
                                      FineOperator,
                                      std::span<const double> initial = {});
Result<std::vector<double>> apply_cell_packed(const System&, std::span<const double> x);
} // namespace chipcae::adapt::cutcell::k2::detail

namespace chipcae::adapt::cutcell::detail {
// Diagnostic access to the same stabilization matrix used in scalar assembly.
Matrix heat_stabilization_matrix(const Mesh&, std::size_t, const Projection&, const Material&);
struct HeatTransferAudit {
    double centroid_integral{}, consistent_integral{}, projected_integral{};
    double relative_volume_defect{}, absolute_L2{}, relative_L2{};
    bool relative_L2_defined{};
};
// Implemented in the package diagnostic, also linked by the coupled diagnostic.
HeatTransferAudit retained_heat_transfer_audit(const Mesh& coarse,
                                               const Mesh& fine,
                                               const cutcell::Solution&,
                                               MechanicsProblem&);
using CoupledTransferAudit = std::function<void(const Mesh& heat_geometry,
                                                const Mesh& mechanics_geometry,
                                                const cutcell::Solution& heat,
                                                const MechanicsProblem&,
                                                const cutcell::Solution& mechanics)>;
Result<LoopReport> run_loop_with_transfer_audit(Background,
                                                const Geometry&,
                                                const HeatProblem&,
                                                MechanicsProblem,
                                                const LoopOptions&,
                                                const CoupledTransferAudit&,
                                                const LoopObserver& = {});
} // namespace chipcae::adapt::cutcell::detail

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
    std::size_t setup_entry_budget{40000000};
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
    std::size_t setup_entry_budget{40000000};
    std::function<std::vector<double>(std::span<const double>)> multiply;
    std::function<std::vector<long double>(std::span<const long double>)> multiply_extended;
};
FineAction fine_action(const System&);
Result<AmgSolve> amg_cg_cell(const System&,
                             std::span<const double> rhs,
                             std::span<const double> initial = {},
                             double tolerance = 2e-13);
} // namespace chipcae::adapt::cutcell::k2::detail

namespace chipcae::adapt::cutcell::k2::detail {
// Diagnostic access to the existing mechanical DWR channel, without a heat solve.
Result<std::vector<double>> mechanical_goal_residual(const Mesh&,
                                                     const MechanicsProblem&,
                                                     const Solution&,
                                                     std::span<const double>);
} // namespace chipcae::adapt::cutcell::k2::detail

namespace chipcae::adapt::cutcell::k2::detail {
// Shared energy normalization used by the elastic polynomial basis.
double energy_amplitude(double energy);
} // namespace chipcae::adapt::cutcell::k2::detail

namespace chipcae::adapt::cutcell::k2::detail {
// MMS-only surface source, assembled by the existing mechanics implementation.
Result<Solution> solve_mechanics_with_interface_source(
    const Mesh&,
    const Problem&,
    const std::function<Vec3(const Vec3&, const Vec3&, int, int)>&,
    FineOperator = FineOperator::Assembled,
    std::size_t setup_entry_budget = 40000000);
} // namespace chipcae::adapt::cutcell::k2::detail

namespace chipcae::adapt::cutcell::k2::detail {
// Portable diagnostic preflight; normal solver policies are unaffected.
Result<std::uint64_t> available_memory_mib();
// Visit the actual local scalar/elastic projectors without a global solve.
Result<bool> visit_mechanics_projections(const Mesh&,
                                         const Materials&,
                                         const std::function<void(std::size_t,
                                                                  std::span<const Dof>,
                                                                  const CellOperator&,
                                                                  const Polynomial&,
                                                                  const Matrix&)>&);
} // namespace chipcae::adapt::cutcell::k2::detail
