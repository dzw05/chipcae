// Compile the unchanged product implementation into this test target only.
// The normal library and the budget 0/1 control solves still call PETSc directly.
#include <petscksp.h>

namespace {
PetscErrorCode
stop_before_restart_iteration(KSP, PetscInt, PetscReal, KSPConvergedReason* reason, void*) {
    // A zero-work restart is deliberate fault injection, not numerical convergence.
    // CONVERGED_ITS keeps the positive-reason exhausted-budget path reachable.
    *reason = KSP_CONVERGED_ITS;
    return PETSC_SUCCESS;
}
PetscErrorCode boundary_kspsolve(KSP ksp, Vec rhs, Vec solution) {
    PetscBool freeze{}, nonzero{};
    PetscCall(PetscOptionsHasName(nullptr, nullptr, "-chipcae_test_freeze_restart", &freeze));
    PetscCall(KSPGetInitialGuessNonzero(ksp, &nonzero));
    if (freeze && nonzero)
        PetscCall(KSPSetConvergenceTest(ksp, stop_before_restart_iteration, nullptr, nullptr));
    return KSPSolve(ksp, rhs, solution);
}
} // namespace

#define KSPSolve boundary_kspsolve
#include "../../../solvers/fem/src/product_thermoelastic.cpp"
#undef KSPSolve
