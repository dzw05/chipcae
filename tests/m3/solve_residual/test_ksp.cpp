#include "result_solve_residual.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <exception>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
namespace solve = chipcae::solve;
void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}
void check(PetscErrorCode code) {
    require(code == PETSC_SUCCESS, "PETSc setup/reference failed: " + std::to_string(code));
}
void near(double actual, double reference, const std::string& message) {
    constexpr double u = 0x1p-53;
    require(std::isfinite(actual) && std::isfinite(reference) &&
                std::abs(actual - reference) <= 100 * u * std::max(1.0, std::abs(reference)),
            message + ": actual=" + std::to_string(actual) +
                ", reference=" + std::to_string(reference));
}
template <class T, PetscErrorCode (*Destroy)(T*)>
struct Handle {
    T value = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (value && Destroy(&value) != PETSC_SUCCESS)
            std::terminate();
    }
};
using Matrix = Handle<Mat, MatDestroy>;
using Vector = Handle<Vec, VecDestroy>;
using Solver = Handle<KSP, KSPDestroy>;
struct PetscSession {
    PetscSession(int& argc, char**& argv) {
        check(PetscInitialize(&argc, &argv, nullptr, nullptr));
    }
    ~PetscSession() {
        if (PetscFinalize() != PETSC_SUCCESS)
            std::terminate();
    }
};
struct System {
    Matrix A;
    Vector x, b, initial;
    Solver ksp;
    explicit System(PetscInt maxits = 100, KSPNormType norm = KSP_NORM_UNPRECONDITIONED) {
        check(MatCreateSeqAIJ(PETSC_COMM_SELF, 8, 8, 3, nullptr, &A.value));
        for (PetscInt i = 0; i < 8; ++i) {
            check(MatSetValue(A.value, i, i, 2, INSERT_VALUES));
            if (i > 0)
                check(MatSetValue(A.value, i, i - 1, -1, INSERT_VALUES));
            if (i < 7)
                check(MatSetValue(A.value, i, i + 1, -1, INSERT_VALUES));
        }
        check(MatAssemblyBegin(A.value, MAT_FINAL_ASSEMBLY));
        check(MatAssemblyEnd(A.value, MAT_FINAL_ASSEMBLY));
        check(MatCreateVecs(A.value, &x.value, &b.value));
        check(VecSet(x.value, 0));
        check(VecDuplicate(x.value, &initial.value));
        check(VecCopy(x.value, initial.value));
        check(VecSet(b.value, 0));
        check(VecSetValue(b.value, 0, 1, INSERT_VALUES));
        check(VecSetValue(b.value, 7, 1, INSERT_VALUES));
        check(VecAssemblyBegin(b.value));
        check(VecAssemblyEnd(b.value));
        check(KSPCreate(PETSC_COMM_SELF, &ksp.value));
        check(KSPSetOperators(ksp.value, A.value, A.value));
        check(KSPSetType(ksp.value, KSPCG));
        PC pc = nullptr;
        check(KSPGetPC(ksp.value, &pc));
        check(PCSetType(pc, PCJACOBI));
        check(KSPSetNormType(ksp.value, norm));
        check(KSPSetInitialGuessNonzero(ksp.value, PETSC_FALSE));
        check(KSPSetTolerances(ksp.value, 1e-12, 1e-50, 1e8, maxits));
    }
    void run() { check(KSPSolve(ksp.value, b.value, x.value)); }
    solve::ResidualStatus record(std::string_view field = "thermal") {
        return solve::record_ksp_true_residual(ksp.value, A.value, x.value, b.value, field);
    }
};
// Independent buffers and operations: no recorder state or recursive KSP norm is used.
double residual(Mat A, Vec x, Vec b) {
    Vector ax, r;
    check(VecDuplicate(b, &ax.value));
    check(VecDuplicate(b, &r.value));
    check(MatMult(A, x, ax.value));
    check(VecCopy(b, r.value));
    check(VecAXPY(r.value, -1, ax.value));
    PetscReal norm = 0;
    check(VecNorm(r.value, NORM_2, &norm));
    return norm;
}
void true_residual_matches_independent_matmult() {
    System s;
    const double initial = residual(s.A.value, s.initial.value, s.b.value);
    near(initial, std::sqrt(2.0), "analytic initial norm");
    s.run();
    const double final = residual(s.A.value, s.x.value, s.b.value);
    require(final < 1e-12, "reference solve must converge before testing recorder");
    auto status = s.record();
    require(status.error.empty(), "record converged solve: " + status.error);
    near(status.record.initial_true_residual, initial, "initial true residual");
    near(status.record.final_true_residual, final, "final true residual");
    // A merely recursive residual can look plausible; changing x must change the recorded truth.
    check(VecShift(s.x.value, .125));
    status = s.record();
    require(status.error.empty(), "record independently perturbed solution: " + status.error);
    const double perturbed = residual(s.A.value, s.x.value, s.b.value);
    require(perturbed > .1, "perturbation must distinguish true and KSP recursive residuals");
    near(status.record.final_true_residual, perturbed, "must recompute residual using supplied x");
}
void records_ksp_pc_iterations_and_reason() {
    System s;
    s.run();
    PetscInt iterations = -1;
    KSPConvergedReason reason = KSP_CONVERGED_ITERATING;
    check(KSPGetIterationNumber(s.ksp.value, &iterations));
    check(KSPGetConvergedReason(s.ksp.value, &reason));
    require(reason > 0, "reference CG must converge");
    for (const auto field : {"thermal", "mechanics"}) {
        const auto status = s.record(field);
        const auto& r = status.record;
        require(status.error.empty(), "metadata recording: " + status.error);
        require(r.field == field, "field must be preserved exactly");
        require(r.ksp_type == "cg", "KSP type must be cg");
        require(r.pc_type == "jacobi", "PC type must be jacobi");
        require(r.iterations >= 0 && r.iterations == iterations,
                "iteration count must match PETSc");
        require(r.converged_reason.starts_with("CONVERGED_"), "symbolic converged reason");
        require(r.converged_reason == KSPConvergedReasons[reason], "exact PETSc symbolic reason");
        require(r.converged, "positive PETSc reason must set converged");
    }
}
void diverged_its_is_error_not_pass() {
    System s(1);
    s.run();
    KSPConvergedReason reason = KSP_CONVERGED_ITERATING;
    check(KSPGetConvergedReason(s.ksp.value, &reason));
    require(reason == KSP_DIVERGED_ITS, "fixture must diverge at maxits=1");
    const auto status = s.record();
    require(status.error == "ksp_not_converged", "divergence must return ksp_not_converged");
    require(!status.record.converged, "divergence cannot be converged");
    require(status.record.converged_reason == "DIVERGED_ITS", "exact divergent reason");
    require(status.record.ksp_type == "cg" && status.record.pc_type == "jacobi" &&
                status.record.iterations == 1 && status.record.field == "thermal",
            "failure record must retain solver metadata");
    near(status.record.initial_true_residual, std::sqrt(2.0), "divergent initial residual");
    near(status.record.final_true_residual,
         residual(s.A.value, s.x.value, s.b.value),
         "divergent final residual");
}
void corrects_preconditioned_norm() {
    System s(100, KSP_NORM_PRECONDITIONED);
    s.run();
    KSPNormType before = KSP_NORM_NONE;
    check(KSPGetNormType(s.ksp.value, &before));
    require(before == KSP_NORM_PRECONDITIONED, "fixture must start preconditioned");
    const auto status = s.record();
    require(status.error.empty(), "norm correction: " + status.error);
    KSPNormType after = KSP_NORM_NONE;
    check(KSPGetNormType(s.ksp.value, &after));
    require(after == KSP_NORM_UNPRECONDITIONED, "recorder must set unpreconditioned norm");
    near(status.record.initial_true_residual, std::sqrt(2.0), "corrected initial residual");
    near(status.record.final_true_residual,
         residual(s.A.value, s.x.value, s.b.value),
         "corrected final residual");
}
void recording_preserves_inputs_and_solver_state() {
    System s;
    s.run();
    Matrix saved_A;
    Vector saved_b, saved_x;
    check(MatDuplicate(s.A.value, MAT_COPY_VALUES, &saved_A.value));
    check(VecDuplicate(s.b.value, &saved_b.value));
    check(VecDuplicate(s.x.value, &saved_x.value));
    check(VecCopy(s.b.value, saved_b.value));
    check(VecCopy(s.x.value, saved_x.value));
    PetscReal rtol = 0, atol = 0, dtol = 0;
    PetscInt maxits = 0, iterations = 0;
    check(KSPGetTolerances(s.ksp.value, &rtol, &atol, &dtol, &maxits));
    check(KSPGetIterationNumber(s.ksp.value, &iterations));
    const auto status = s.record();
    require(status.error.empty(), "state-preserving record: " + status.error);
    PetscBool equal = PETSC_FALSE;
    check(MatEqual(s.A.value, saved_A.value, &equal));
    require(equal, "A must remain unchanged");
    check(VecEqual(s.b.value, saved_b.value, &equal));
    require(equal, "b must remain unchanged");
    check(VecEqual(s.x.value, saved_x.value, &equal));
    require(equal, "x must remain unchanged");
    PetscReal after_rtol = 0, after_atol = 0, after_dtol = 0;
    PetscInt after_maxits = 0, after_iterations = 0;
    check(KSPGetTolerances(s.ksp.value, &after_rtol, &after_atol, &after_dtol, &after_maxits));
    check(KSPGetIterationNumber(s.ksp.value, &after_iterations));
    // Configuration must be preserved bit for bit; this is not a residual tolerance check.
    auto same_bits = [](PetscReal a, PetscReal b) {
        return std::bit_cast<std::array<std::byte, sizeof(PetscReal)>>(a) ==
               std::bit_cast<std::array<std::byte, sizeof(PetscReal)>>(b);
    };
    require(same_bits(rtol, after_rtol) && same_bits(atol, after_atol) &&
                same_bits(dtol, after_dtol) && maxits == after_maxits &&
                iterations == after_iterations,
            "recording cannot rerun KSP or alter tolerances/iteration count");
}
} // namespace

int main(int argc, char** argv) {
    PetscSession session(argc, argv);
    int failed = 0;
    auto run = [&](const std::string& name, const std::function<void()>& body) {
        try {
            body();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failed;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    };
    run("true_residual_matches_independent_matmult", true_residual_matches_independent_matmult);
    run("records_ksp_pc_iterations_and_reason", records_ksp_pc_iterations_and_reason);
    run("diverged_its_is_error_not_pass", diverged_its_is_error_not_pass);
    run("corrects_preconditioned_norm", corrects_preconditioned_norm);
    run("recording_preserves_inputs_and_solver_state", recording_preserves_inputs_and_solver_state);
    run("nonzero_initial_guess_is_not_reported_as_rhs_norm", [] {
        System s;
        check(VecSet(s.x.value, .25));
        check(KSPSetInitialGuessNonzero(s.ksp.value, PETSC_TRUE));
        s.run();
        const auto status = s.record();
        require(!status.error.empty(),
                "post-solve recorder cannot recover a nonzero initial guess");
        require(!status.record.converged, "unsupported initial residual cannot report success");
        require(status.record.ksp_type == "cg" && status.record.pc_type == "jacobi",
                "unsupported initial guess must retain metadata");
    });
    run("invalid_field_is_case_sensitive", [] {
        System s;
        require(s.record("Thermal").error == "invalid_field", "Thermal must be invalid_field");
    });
    for (int missing = 0; missing < 4; ++missing)
        run("null_petsc_object_" + std::to_string(missing), [=] {
            System s;
            const auto status =
                solve::record_ksp_true_residual(missing == 0 ? nullptr : s.ksp.value,
                                                missing == 1 ? nullptr : s.A.value,
                                                missing == 2 ? nullptr : s.x.value,
                                                missing == 3 ? nullptr : s.b.value,
                                                "thermal");
            require(status.error == "null_petsc_object", "each null handle must be rejected");
        });
    run("unsolved_ksp_reason_zero_is_not_converged", [] {
        System s;
        const auto status = s.record();
        require(status.error == "ksp_not_converged", "unsolved KSP cannot report success");
        require(!status.record.converged, "reason zero cannot be converged");
        require(status.record.converged_reason == "CONVERGED_ITERATING", "reason zero symbol");
        near(status.record.final_true_residual, std::sqrt(2.0), "unsolved residual");
    });
    for (const double value :
         {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        for (const bool rhs : {false, true})
            run(std::string("nonfinite_") + (std::isnan(value) ? "nan_" : "inf_") +
                    (rhs ? "rhs" : "solution"),
                [=] {
                    System s;
                    s.run();
                    check(VecSet(rhs ? s.b.value : s.x.value, value));
                    require(s.record().error == "nonfinite_residual",
                            "nonfinite norm must be rejected");
                });
    }
    return failed ? 1 : 0;
}
