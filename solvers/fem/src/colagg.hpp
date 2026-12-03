#pragma once

#include <cstdint>
#include <petscksp.h>
#include <petscmat.h>
#include <stdexcept>
#include <vector>

namespace chipcae::fem {

struct ColaggUnsupported : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct ColaggMaps {
    // Length n_nodes. Row 3*i+c of A_q1 is node i, component c in {0,1,2} (byVDIM).
    // Column IDs are contiguous from zero, ordered on the sorted Cartesian axes.
    std::vector<int> column_id;
    std::vector<int> layer_lo;
    std::vector<int> layer_hi;
};

struct ColaggCoordinates {
    std::vector<double> x, y, z; // each length n_nodes
};

struct ColaggConstraints {
    // Exactly six 3-2-1 essential Q1 byVDIM indices, already DIAG_ONE in A_q1.
    std::vector<PetscInt> essential_dofs;
};

struct ColaggOptions {
    double rtol = 1e-12;
    double atol = 0.0;
    int max_iter = 1000;
    int chebyshev_degree = 2;
    int inplane_m = 4;
    int inplane_n = 4;
    bool smoothed_inplane = true;
    bool three_level = false;
};

struct ColaggHierarchy {
    Mat P1 = nullptr; // Q1 <- column-layer, owned
    Mat A1 = nullptr; // P1^T A_q1 P1, owned
    Mat P2 = nullptr; // column-layer <- in-plane, owned; nullptr if three_level
    Mat A0 = nullptr; // P2^T A1 P2, owned; nullptr if three_level
    PetscInt n_q1 = 0;
    PetscInt n_colagg = 0;
    PetscInt n_coarse = 0;
    PetscInt n_rank3_aggregates_p1 = 0;
    PetscInt n_rank_deficient_aggregates_p2 = 0;

    ColaggHierarchy() = default;
    ~ColaggHierarchy();
    ColaggHierarchy(const ColaggHierarchy&) = delete;
    ColaggHierarchy& operator=(const ColaggHierarchy&) = delete;
    ColaggHierarchy(ColaggHierarchy&& other) noexcept;
    ColaggHierarchy& operator=(ColaggHierarchy&& other) noexcept;
};

// Attaches orthonormal geometric rigid-body modes to the caller's A_q1,
// replacing its near-nullspace metadata; matrix entries are unchanged.
ColaggHierarchy build_colagg_hierarchy(Mat A_q1,
                                       const ColaggMaps& maps,
                                       const ColaggCoordinates& xyz,
                                       const ColaggConstraints& constraints,
                                       const ColaggOptions& options = {});

// P_q2q1 is the raw geometric transfer. Setup retains it unchanged and installs
// a private G6 copy (essential columns inject only at the six vertex anchors).
// Q2 mode installs private direct RAP operators starting with P_c^T A_q2 P_c
// at Q1, then using P1 and P2; PCMG retains these matrices. The supplied Q1
// hierarchy remains unchanged and is used directly in Q1 mode.
// A_fine is the operator at the finest PCMG level and must be the same Mat
// pointer as the corresponding input:
//   - Q2 mode: A_q2 and P_q2q1 are both non-null; A_fine must equal A_q2;
//     PCMG has four levels if three_level is false, three if true.
//   - Q1 mode: A_q2 and P_q2q1 are both null; A_fine must equal the A_q1
//     pointer passed to build_colagg_hierarchy.
// A mixed null / non-null pair, or an A_fine pointer that does not match,
// throws ColaggUnsupported. Caller owns ksp, A_q1, A_q2, P_q2q1 and the
// Vecs; hierarchy owns P1/A1/P2/A0. In Q2 mode setup also replaces A_q2's
// near-nullspace metadata with orthonormal geometric rigid-body modes.
void setup_colagg_ksp(KSP ksp,
                      Mat A_fine,
                      const ColaggHierarchy& hierarchy,
                      Mat A_q2,
                      Mat P_q2q1,
                      const ColaggOptions& options = {});

struct ColaggSolveRecord {
    std::uint32_t iterations = 0;
    // Positive KSP reason AND explicit true relative residual <= 1e-12.
    // This acceptance flag keeps the fixed gate even if options.rtol is looser.
    PetscBool converged = PETSC_FALSE;
    KSPConvergedReason reason = KSP_CONVERGED_ITERATING;
    double true_rel_residual = 0;
    double omega_inf = 0;
    double floor_theory = 0;
    double setup_seconds = 0;
    double solve_seconds = 0;
    double wu_seconds = 0;
    double wu_per_digit = 0;
    double peak_rss_mib = 0;
    PetscInt coarse_n = 0;
    PetscInt coarse_nnz = 0;
    PetscInt coarse_factor_nnz = 0;
    double coarse_factor_bytes = 0; // Analytic native SeqAIJ LU storage; NaN if not applicable.
    double coarse_factor_seconds = 0;
    double coarse_solve_seconds = 0;
};

ColaggSolveRecord
solve_colagg(KSP ksp, Vec b, Vec x, Mat A_fine, const ColaggOptions& options = {});

} // namespace chipcae::fem
