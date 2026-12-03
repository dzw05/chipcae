#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace chipcae::adapt {
template <class T>
struct Result {
    std::optional<T> value;
    std::string error;
    explicit operator bool() const { return value.has_value(); }
};
// Stable input index is the unique key; ties sort by ascending index. Indicators
// are squared local norms (already nonnegative), not unsquared norms.
Result<std::vector<std::size_t>> doerfler(std::span<const double> squared_indicators, double theta);
} // namespace chipcae::adapt

namespace chipcae::adapt {
struct Matrix {
    std::size_t rows{}, cols{};
    std::vector<double> entries;
    Matrix() = default;
    Matrix(std::size_t row_count, std::size_t column_count);
    double& operator()(std::size_t i, std::size_t j);
    double operator()(std::size_t i, std::size_t j) const;
};

enum class Field { HeatFlux, SymmetricStress };
// An adapter assembles an H(div) polynomial basis: B encodes exact divergence,
// shared normal traces and Neumann data; stress bases must be symmetric.
// M is the SPD integral of k^{-1} or C^{-1}, including tensor shear factors.
// Every constraint must be independent. Dependent/inconsistent rows fail.
struct EquilibrationSystem {
    Matrix metric;
    Matrix constraints;
    std::vector<double> discrete;
    std::vector<double> loads;
    std::optional<double> relative_equilibrium_tolerance;
    double data_oscillation_bound{}; // energy units, NOT folded into reconstruction
};
struct Reconstruction {
    Field field{};
    std::vector<double> coefficients;
    std::vector<double> correction;
    double energy_bound{};
    double relative_equilibrium_residual{};
    double data_oscillation_bound{};
};
Result<Reconstruction> equilibrated_heat(const EquilibrationSystem&);
Result<Reconstruction> equilibrated_stress(const EquilibrationSystem&);

struct GoalEstimate {
    double eta{};
    std::vector<double> indicators; // squared local contributions, stable input order
};
// Pair a statically admissible correction with a certified adjoint representation.
// eta_Q = |delta_sigma . w + offset| + eta_energy * eta_dual
//       + osc * (||w||_{M^-1} + eta_dual) + nonlinear_remainder.
// offset is a KNOWN signed correction (e.g. moving maximum); uncertain parts
// belong in the nonnegative remainder. Missing dual/remainder bounds fail.
Result<GoalEstimate> equilibrated_goal(const EquilibrationSystem&,
                                       const Reconstruction&,
                                       std::span<const double> dual_weights,
                                       std::optional<double> dual_energy_error_bound,
                                       double signed_goal_offset,
                                       std::optional<double> nonlinear_remainder_bound);
// R(z+ - I_h z+) including volume, face, boundary, algebraic residual entries.
// Supply a certified nonlinear remainder for non-linear QoIs; zero is explicit.
Result<GoalEstimate> dwr(std::span<const double> residual,
                         std::span<const double> enriched_adjoint_defect,
                         double signed_goal_offset,
                         std::optional<double> nonlinear_remainder_bound);
} // namespace chipcae::adapt
