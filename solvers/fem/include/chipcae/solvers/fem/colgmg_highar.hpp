#pragma once

#include <petscksp.h>
#include <stdexcept>
#include <vector>

namespace chipcae::fem {

struct ColgmgHighArUnsupported : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct ColgmgHighArInput {
    // Borrowed serial Q2 AIJ matrix; row 3*i+c is component c of node i.
    // Essential rows/columns are eliminated with unit diagonal.
    Mat A = nullptr;
    // Arrays share the matrix's node order. Column ids are contiguous from zero;
    // nodes in a column share x/y and span z (single-node columns are allowed).
    std::vector<int> column_id;
    std::vector<double> x, y, z;
    std::vector<PetscInt> essential_dofs; // exactly 6 (3-2-1), no duplicates
};

struct ColgmgHighArOptions {
    int chebyshev_degree = 2; // positive
    int max_restarts = 3;     // 0..3, after reason>0 (total iterations <= 1000)
};

struct ColgmgHighArRecord {
    PetscInt iterations = 0, restarts = 0;
    int ksp_reason = 0;
    bool converged = false; // reason>0 && true_rel_residual<=1e-12 && iterations<=1000
    double true_rel_residual = 0, omega_inf = 0, floor_theory = 0;
    double setup_seconds = 0, solve_seconds = 0, wu_seconds = 0, wu_per_digit = 0;
    double flops_solve = 0, e_count = 0, peak_rss_mib = 0;
    PetscInt coarse_n = 0, coarse_nnz = 0;
    double coarse_factor_nnz = 0, coarse_factor_seconds = 0;
};

// Configure the caller-owned KSP and solve into x (b and x must be distinct).
// PETSc must be initialized. KSP retains its configured preconditioner on return,
// for inspection or subsequent solves, and preserves caller monitors/callbacks.
// Unsupported inputs throw ColgmgHighArUnsupported; solver errors throw runtime_error.
ColgmgHighArRecord solve_colgmg_highar(
    KSP ksp, Vec b, Vec x, const ColgmgHighArInput& in, const ColgmgHighArOptions& opt = {});

} // namespace chipcae::fem
