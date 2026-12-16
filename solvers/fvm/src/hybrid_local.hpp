#pragma once

#include "mfd_local.hpp"

namespace chipcae::solvers::fvm::detail {
struct LocalHybrid {
    Dense W, L, b, S;
    long double alpha = 0;
    double condition = 0;
    bool uses_tpfa = false;
};
// TPFA only on orthogonal hexahedra with aligned conductivity; otherwise HMM.
Expected<LocalHybrid> build_local_hybrid(const FvGrid&, std::size_t, const std::array<double, 3>&);
} // namespace chipcae::solvers::fvm::detail
