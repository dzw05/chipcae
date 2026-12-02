#include "vem_k2_solve.hpp"

namespace chipcae::fem::detail {
namespace {
using chipcae::mesh::Error;
Error fail(const char* path, const char* reason) {
    return Error{path, reason};
}
} // namespace

Expected<PrismK2SolveResult> solve_prism_k2(const K2Matrix& stiffness,
                                            std::span<const double> load,
                                            std::span<const PrismK2Essential> essentials) {
    if (!k2::valid(stiffness) || stiffness.rows == 0 || stiffness.rows != stiffness.cols ||
        load.size() != stiffness.rows || !k2::finite(load)) {
        return fail("vem/k2/solve/input", "missing, nonfinite, or non-square reduced operator");
    }
    const std::size_t n = stiffness.rows;
    if (essentials.empty() || essentials.size() >= n) {
        return fail("vem/k2/solve/essential", "a proper nonempty essential subset is required");
    }
    std::vector<char> is_essential(n, 0);
    std::vector<double> displacement(n, 0.0);
    for (const auto& essential : essentials) {
        if (essential.dof >= n || !std::isfinite(essential.value) || is_essential[essential.dof]) {
            return fail("vem/k2/solve/essential", "invalid, nonfinite, or duplicate essential dof");
        }
        is_essential[essential.dof] = 1;
        displacement[essential.dof] = essential.value;
    }
    std::vector<std::size_t> free_dofs;
    free_dofs.reserve(n - essentials.size());
    for (std::size_t i = 0; i < n; ++i) {
        if (!is_essential[i]) {
            free_dofs.push_back(i);
        }
    }
    if (free_dofs.empty() || free_dofs.size() != n - essentials.size()) {
        return fail("vem/k2/solve/essential", "a proper nonempty essential subset is required");
    }
    const std::size_t m = free_dofs.size();
    K2Matrix k_free(m, m);
    K2Matrix f_free(m, 1);
    for (std::size_t i = 0; i < m; ++i) {
        const auto row = free_dofs[i];
        f_free(i, 0) = load[row];
        for (std::size_t j = 0; j < n; ++j) {
            if (is_essential[j]) {
                f_free(i, 0) -= stiffness(row, j) * displacement[j];
            }
        }
        for (std::size_t j = 0; j < m; ++j) {
            k_free(i, j) = stiffness(row, free_dofs[j]);
        }
    }
    if (!k2::finite(k_free.values) || !k2::finite(f_free.values)) {
        return fail("vem/k2/solve/input", "nonfinite free block or reduced load");
    }
    double reduced_squares = 0.0;
    for (std::size_t i = 0; i < m; ++i) {
        reduced_squares += f_free(i, 0) * f_free(i, 0);
    }
    if (reduced_squares == 0.0) {
        // Contract: zero RHS takes an explicit zero-solution branch, never the
        // factorization, and its true residual is checked directly.
        PrismK2SolveResult result;
        result.reduced = std::move(displacement);
        double residual_squares = 0.0;
        for (std::size_t i = 0; i < m; ++i) {
            double residual = -f_free(i, 0);
            for (std::size_t j = 0; j < m; ++j) {
                residual += k_free(i, j) * result.reduced[free_dofs[j]];
            }
            residual_squares += residual * residual;
        }
        result.true_residual_norm = std::sqrt(residual_squares);
        result.rhs_norm = 0.0;
        if (!(result.true_residual_norm == 0.0)) {
            return fail("vem/k2/solve/residual", "zero-RHS branch has a nonzero true residual");
        }
        result.reason = 1;
        return result;
    }
    auto solved = k2::solve(k_free, f_free);
    if (!solved) {
        return fail("vem/k2/solve/factor", "singular or nonfinite free block");
    }
    for (std::size_t i = 0; i < m; ++i) {
        displacement[free_dofs[i]] = (*solved)(i, 0);
    }
    const auto applied = k2::multiply(k_free, *solved);
    double residual_squares = 0.0, load_squares = 0.0;
    for (std::size_t i = 0; i < m; ++i) {
        const double residual = applied(i, 0) - f_free(i, 0);
        residual_squares += residual * residual;
        load_squares += f_free(i, 0) * f_free(i, 0);
    }
    PrismK2SolveResult result;
    result.reduced = std::move(displacement);
    result.true_residual_norm = std::sqrt(residual_squares);
    result.rhs_norm = std::sqrt(load_squares);
    result.reason = 1;
    if (!std::isfinite(result.true_residual_norm) || !std::isfinite(result.rhs_norm) ||
        !(result.true_residual_norm <= kK2TrueResidualDoor * result.rhs_norm)) {
        return fail("vem/k2/solve/residual", "true residual failed multiplicative R5 gate");
    }
    return result;
}

Expected<PrismK2SolveResult> solve_prism_k2(const PrismK2WireAssembly& assembly,
                                            std::span<const PrismK2Essential> essentials) {
    return solve_prism_k2(assembly.stiffness, assembly.load, essentials);
}

} // namespace chipcae::fem::detail
