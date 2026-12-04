#pragma once
#include "chipcae/adapt/cutcell/vem1.hpp"

namespace chipcae::adapt::cutcell {
// Rows are keyed by full scalar DOF index; nodes retain their input order.
// Missing constrained components are omitted, never invented or merged.
struct AmgSpace {
    std::vector<std::size_t> node;
    std::vector<std::vector<double>> modes;
    CsrMatrix vertex_prolongation;
    std::shared_ptr<AmgSpace> vertex_space;
};
AmgSpace amg_space(std::span<const Vec3> points,
                   std::span<const std::size_t> free_indices,
                   std::size_t components);
struct AmgSolve : SolveStats {
    std::vector<long double> x;
    std::size_t iterations{};
    double relative_residual{};
};
Result<AmgSolve> amg_cg(const CsrMatrix&,
                        std::span<const double> rhs,
                        const AmgSpace&,
                        std::span<const double> initial = {},
                        double tolerance = 2e-13);
} // namespace chipcae::adapt::cutcell
