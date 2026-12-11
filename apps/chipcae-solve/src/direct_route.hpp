#pragma once

// Product direct-solver route: supernodal Cholesky when the system is large
// enough and the factor succeeds, otherwise PETSc LU. Tests call this same
// type, so a non-positive-definite matrix exercises the product fallback.

#include "metis_order.hpp"
#include "supernodal_spd.hpp"

#include <chrono>
#include <cstdlib>
#include <petscksp.h>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace chipcae::solve {

struct DirectRoute {
    SupernodalSpd supernodal;
    Mat mat = nullptr;
    Vec rhs = nullptr;
    Vec solution = nullptr;
    KSP ksp = nullptr;
    bool used_super = false;
    double factor_seconds = 0;
    std::string backend = "petsc-lu";
    std::string ordering = "petsc_nd";
    std::string reason;
    std::int64_t factor_nnz = 0;
    std::int64_t peak_bytes = 0;
    std::string event;

    DirectRoute() = default;
    DirectRoute(const DirectRoute&) = delete;
    DirectRoute& operator=(const DirectRoute&) = delete;
    ~DirectRoute() {
        KSPDestroy(&ksp);
        VecDestroy(&rhs);
        VecDestroy(&solution);
        MatDestroy(&mat);
    }

    // rows/columns/values are the scaled CSR. scaled_rhs and scaled_solution
    // are caller-owned arrays of length n; the PETSc vectors alias them.
    void run(int n,
             const int* rows,
             const int* columns,
             const PetscScalar* values,
             double* scaled_rhs,
             double* scaled_solution,
             const std::string& name,
             bool k1_ir) {
        auto check = [](PetscErrorCode code) {
            if (code)
                throw std::runtime_error("PETSc error " + std::to_string(code));
        };
        // Adapt only for PETSc calls. Equal size alone does not permit aliasing.
        auto indices = []<class Index>(const Index* source,
                                       std::size_t count,
                                       std::vector<PetscInt>& storage) -> const PetscInt* {
            if constexpr (std::is_same_v<Index, PetscInt>)
                return source;
            else {
                storage.assign(source, source + count);
                return storage.data();
            }
        };
        const bool force_petsc = [] {
            const char* mode = std::getenv("CHIPCAE_DIRECT_BACKEND");
            if (!mode || std::string(mode) == "auto")
                return false;
            if (std::string(mode) == "petsc-lu")
                return true;
            throw std::runtime_error("CHIPCAE_DIRECT_BACKEND must be auto or petsc-lu");
        }();
        backend = "petsc-lu";
        reason = "n_at_most_" + std::to_string(kSupernodalMinOrder);
        if (k1_ir)
            reason = "k1_ir";
        else if (force_petsc)
            reason = "forced_petsc_lu";
        bool ordered = false;
        if (!k1_ir && !force_petsc && n > kSupernodalMinOrder) {
            if (!csr_symmetric(n, rows, columns, values))
                reason = "not_symmetric";
            else {
                std::vector<int> permutation;
                const int block = name == "U" && n % 3 == 0 ? 3 : 1;
#if defined(MFEM_USE_METIS)
                ordered = metis_permutation(n, rows, columns, permutation, block);
#endif
                if (!ordered) {
                    std::vector<PetscInt> ordering_rows, ordering_columns;
                    struct OrderingMatrix {
                        Mat value = nullptr;
                        ~OrderingMatrix() { MatDestroy(&value); }
                    } ordering_mat;
                    const auto* petsc_rows =
                        indices(rows, static_cast<std::size_t>(n) + 1, ordering_rows);
                    const auto* petsc_columns =
                        indices(columns, static_cast<std::size_t>(rows[n]), ordering_columns);
                    // ND only reads the graph. Borrow CSR for this temporary Mat;
                    // destroy it before either the arrays or the factor are released.
                    check(MatCreateSeqAIJWithArrays(PETSC_COMM_SELF,
                                                    n,
                                                    n,
                                                    const_cast<PetscInt*>(petsc_rows),
                                                    const_cast<PetscInt*>(petsc_columns),
                                                    const_cast<PetscScalar*>(values),
                                                    &ordering_mat.value));
                    IS row_perm = nullptr, col_perm = nullptr;
                    check(MatGetOrdering(ordering_mat.value, MATORDERINGND, &row_perm, &col_perm));
                    const PetscInt* order = nullptr;
                    check(ISGetIndices(row_perm, &order));
                    permutation.resize(static_cast<std::size_t>(n));
                    for (int i = 0; i < n; ++i)
                        permutation[static_cast<std::size_t>(i)] = static_cast<int>(order[i]);
                    check(ISRestoreIndices(row_perm, &order));
                    if (col_perm != row_perm)
                        check(ISDestroy(&col_perm));
                    check(ISDestroy(&row_perm));
                    check(MatDestroy(&ordering_mat.value));
                }
                const auto factor_begin = std::chrono::steady_clock::now();
                used_super = supernodal.factor(n, rows, columns, values, permutation.data());
                factor_seconds =
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - factor_begin)
                        .count();
                if (!used_super) {
                    factor_seconds = 0;
                    reason = supernodal.reject_reason() && supernodal.reject_reason()[0]
                                 ? supernodal.reject_reason()
                                 : "not_positive_definite";
                    // Keep the reason, then free the rejected factor and all its
                    // symbolic/work arrays before allocating the LU matrix/factor.
                    supernodal = SupernodalSpd{};
                } else {
                    backend = "supernodal";
                    reason = ordered ? "metis_nd" : "petsc_nd";
                    ordering = reason;
                }
            }
        }
        if (used_super) {
            supernodal.solve(scaled_rhs, scaled_solution);
            factor_nnz = supernodal.factor_nnz();
            peak_bytes = supernodal.peak_bytes();
        } else {
            std::vector<PetscInt> lu_rows, lu_columns;
            const auto* petsc_rows = indices(rows, static_cast<std::size_t>(n) + 1, lu_rows);
            const auto* petsc_columns =
                indices(columns, static_cast<std::size_t>(rows[n]), lu_columns);
            check(MatCreateSeqAIJ(PETSC_COMM_SELF, n, n, 0, nullptr, &mat));
            check(MatSeqAIJSetPreallocationCSR(mat, petsc_rows, petsc_columns, values));
            // The Mat owns a copy; the conversion arrays need not overlap LU.
            std::vector<PetscInt>().swap(lu_rows);
            std::vector<PetscInt>().swap(lu_columns);
            check(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, n, scaled_rhs, &rhs));
            check(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, n, scaled_solution, &solution));
            if (!ksp)
                check(KSPCreate(PETSC_COMM_SELF, &ksp));
            check(KSPSetOperators(ksp, mat, mat));
            check(KSPSetType(ksp, KSPPREONLY));
            PC pc = nullptr;
            check(KSPGetPC(ksp, &pc));
            check(PCSetType(pc, PCLU));
            check(PCFactorSetMatSolverType(pc, MATSOLVERPETSC));
            check(PCFactorSetMatOrderingType(pc, MATORDERINGND));
            const auto factor_begin = std::chrono::steady_clock::now();
            check(KSPSetUp(ksp));
            factor_seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - factor_begin)
                    .count();
            for (int i = 0; i < n; ++i)
                scaled_solution[i] = 0;
            check(KSPSolve(ksp, rhs, solution));
            KSPConvergedReason converged = KSP_CONVERGED_ITERATING;
            check(KSPGetConvergedReason(ksp, &converged));
            if (converged < 0)
                throw std::runtime_error("PETSc LU failed");
            Mat factor = nullptr;
            check(PCFactorGetMatrix(pc, &factor));
            MatInfo info;
            check(MatGetInfo(factor, MAT_LOCAL, &info));
            factor_nnz = static_cast<std::int64_t>(info.nz_used);
            peak_bytes = static_cast<std::int64_t>(info.memory);
        }
        event = format_direct_backend_event(backend, reason, n, factor_nnz, peak_bytes);
    }
};

} // namespace chipcae::solve
