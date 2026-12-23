#pragma once
#include <cstdint>
#include <petscksp.h>
#include <petscmat.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace chipcae::fem::detail {

struct ColgmgHighArUnsupported : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct ColgmgHighArInput {
    Mat A = nullptr;             // Q2 AIJ, byVDIM (row 3*i+c), essential rows eliminated (diag 1)
    std::vector<int> column_id;  // per Q2 node, contiguous from 0
    std::vector<double> x, y, z; // per Q2 node
    std::vector<PetscInt> essential_dofs; // exactly 6 (3-2-1), no duplicates
};

struct ColgmgHighArOptions {
    int chebyshev_degree = 2;
    int max_restarts = 3; // standard CG restarts after reason>0 (total its <= 1000)
    // Callers can tighten the component limits, including across restarts.
    double rtol = 1e-12;
    PetscInt max_iter = 1000;
};

struct ColgmgHighArHierarchy { // owns P, A_c; move-only
    Mat P = nullptr;
    Mat A_c = nullptr;
    PetscInt n_aggregates = 0, n_rank3_aggregates = 0, coarse_n = 0;
    ~ColgmgHighArHierarchy();
    ColgmgHighArHierarchy() = default;
    ColgmgHighArHierarchy(const ColgmgHighArHierarchy&) = delete;
    ColgmgHighArHierarchy& operator=(const ColgmgHighArHierarchy&) = delete;
    ColgmgHighArHierarchy(ColgmgHighArHierarchy&&) noexcept;
    ColgmgHighArHierarchy& operator=(ColgmgHighArHierarchy&&) noexcept;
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

ColgmgHighArHierarchy build_colgmg_highar(const ColgmgHighArInput& in);
void setup_colgmg_highar_ksp(KSP ksp,
                             const ColgmgHighArInput& in,
                             ColgmgHighArHierarchy& h,
                             const ColgmgHighArOptions& opt = {});
ColgmgHighArRecord solve_colgmg_highar(
    KSP ksp, Vec b, Vec x, const ColgmgHighArInput& in, const ColgmgHighArOptions& opt = {});

} // namespace chipcae::fem::detail
