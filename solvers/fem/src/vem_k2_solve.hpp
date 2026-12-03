#pragma once

#include "vem_k2_algebra.hpp"
#include "vem_k2_wire.hpp"

#include <span>

namespace chipcae::fem::detail {

// R5-shaped multiplicative true-residual ceiling. Same value as the k=1 kernel
// and the product thermoelastic hook. This is not a tightness relaxation.
inline constexpr double kK2TrueResidualDoor = 1e-7;

struct PrismK2Essential {
    std::size_t dof = 0; // Index into Kr / fr, node-major 3*a+c.
    double value = 0.0;
};

struct PrismK2SolveResult {
    std::vector<double> reduced; // All Kr dofs; essentials restored.
    double true_residual_norm = 0.0;
    double rhs_norm = 0.0;
    int reason = 0; // 1 = factorization succeeded and the R5 residual passed.
};

// Symmetric elimination of a proper essential subset, dense pivoted solve of
// the free block, then the true residual
//     ||K_ff u_f - (f_f - K_fe g)||_2  <=  kK2TrueResidualDoor * ||f_f - K_fe g||_2.
// Missing, nonfinite, singular, empty-free, empty-essential, or duplicate data
// fail closed. No row is silently regularized.
Expected<PrismK2SolveResult> solve_prism_k2(const K2Matrix& stiffness,
                                            std::span<const double> load,
                                            std::span<const PrismK2Essential> essentials);

Expected<PrismK2SolveResult> solve_prism_k2(const PrismK2WireAssembly& assembly,
                                            std::span<const PrismK2Essential> essentials);

} // namespace chipcae::fem::detail
