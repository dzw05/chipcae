#pragma once
#include "chipcae/adapt/cutcell/vem1.hpp"

namespace chipcae::adapt::cutcell {
// In-tree simplicial LDL^T with nested-dissection ordering. The acceptance
// criterion is the same true residual <= 8*tolerance used by PCG.
struct DirectSolve {
    // Retain the refined iterate: rounding thin-layer displacements to double
    // can violate the true residual even when the extended iterate satisfies it.
    std::vector<long double> x;
    std::size_t iterations{};
    double relative_residual{};
};
Result<DirectSolve> sparse_direct(const CsrMatrix&,
                                  std::span<const double> rhs,
                                  double tolerance = 2e-13,
                                  std::span<const Vec3> ordering_points = {});
} // namespace chipcae::adapt::cutcell
