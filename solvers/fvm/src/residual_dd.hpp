#pragma once

#include "petsc_util.hpp"

#include <cmath>
#include <limits>

namespace chipcae::solvers::fvm::detail {
// Array guards restore PETSc locks even when a later PETSc operation fails.
struct ReadArray {
    Vec vector;
    const PetscScalar* values = nullptr;
    bool active = false;
    explicit ReadArray(Vec v) : vector(v) {}
    ReadArray(const ReadArray&) = delete;
    ReadArray& operator=(const ReadArray&) = delete;
    PetscErrorCode get() {
        const auto code = VecGetArrayRead(vector, &values);
        active = code == PETSC_SUCCESS;
        return code;
    }
    ~ReadArray() {
        if (active)
            VecRestoreArrayRead(vector, &values);
    }
    PetscErrorCode restore() {
        const auto code = VecRestoreArrayRead(vector, &values);
        if (!code)
            active = false;
        return code;
    }
};
struct WriteArray {
    Vec vector;
    PetscScalar* values = nullptr;
    bool active = false;
    explicit WriteArray(Vec v) : vector(v) {}
    WriteArray(const WriteArray&) = delete;
    WriteArray& operator=(const WriteArray&) = delete;
    PetscErrorCode get() {
        const auto code = VecGetArray(vector, &values);
        active = code == PETSC_SUCCESS;
        return code;
    }
    ~WriteArray() {
        if (active)
            VecRestoreArray(vector, &values);
    }
    PetscErrorCode restore() {
        const auto code = VecRestoreArray(vector, &values);
        if (!code)
            active = false;
        return code;
    }
};

// Ogita--Rump--Oishi (2005), Dot2: TwoProd via explicit FMA and Knuth TwoSum.
// Both errors enter the low accumulator; high + low rounds the row once to double.
// No extended scalar type or implicit multiply-add contraction is required.
inline PetscErrorCode residual_dd(Mat A, Vec b, const PetscScalar* x_all, Vec r) {
    PetscFunctionBegin;
    PetscInt lo = 0, hi = 0;
    PetscCall(MatGetOwnershipRange(A, &lo, &hi));
    ReadArray loads(b);
    WriteArray output(r);
    PetscCall(loads.get());
    PetscCall(output.get());
    for (PetscInt i = lo; i < hi; ++i) {
        PetscInt n = 0;
        const PetscInt* columns = nullptr;
        const PetscScalar* entries = nullptr;
        PetscCall(MatGetRow(A, i, &n, &columns, &entries));
        double high = loads.values[i - lo], low = 0;
        for (PetscInt j = 0; j < n; ++j) {
            const double a = -entries[j], x = x_all[columns[j]];
            const double product = a * x;
            const double product_error = std::fma(a, x, -product);
            const double sum = high + product;
            const double part = sum - high;
            const double addition_error = (high - (sum - part)) + (product - part);
            low += addition_error + product_error;
            high = sum;
        }
        output.values[i - lo] = high + low;
        PetscCall(MatRestoreRow(A, i, &n, &columns, &entries));
    }
    PetscCall(output.restore());
    PetscCall(loads.restore());
    PetscFunctionReturn(PETSC_SUCCESS);
}

inline PetscErrorCode
gated_rho(Mat A, Vec b, const PetscScalar* x_all, PetscReal bnorm, Vec work, PetscReal* rho) {
    PetscFunctionBegin;
    PetscCall(residual_dd(A, b, x_all, work));
    PetscReal norm = 0;
    PetscCall(VecNorm(work, NORM_2, &norm));
    *rho = norm / bnorm;
    PetscFunctionReturn(PETSC_SUCCESS);
}

// Record only: epsilon * || |A| |x| ||_2 / ||b||_2. For zero RHS report zero
// if the numerator is zero, infinity otherwise. Neither value affects acceptance.
inline PetscErrorCode floor_rel(Mat A, const PetscScalar* x_all, PetscReal bnorm, PetscReal* out) {
    PetscFunctionBegin;
    Vector sums;
    PetscCall(MatCreateVecs(A, nullptr, &sums.value));
    PetscInt lo = 0, hi = 0;
    PetscCall(MatGetOwnershipRange(A, &lo, &hi));
    WriteArray rows(sums.value);
    PetscCall(rows.get());
    for (PetscInt i = lo; i < hi; ++i) {
        PetscInt n = 0;
        const PetscInt* columns = nullptr;
        const PetscScalar* entries = nullptr;
        PetscCall(MatGetRow(A, i, &n, &columns, &entries));
        double sum = 0;
        for (PetscInt j = 0; j < n; ++j) {
            const double term = std::abs(entries[j]) * std::abs(x_all[columns[j]]);
            sum += term;
        }
        rows.values[i - lo] = sum;
        PetscCall(MatRestoreRow(A, i, &n, &columns, &entries));
    }
    PetscCall(rows.restore());
    PetscReal norm = 0;
    PetscCall(VecNorm(sums.value, NORM_2, &norm));
    *out = bnorm == 0 ? (norm == 0 ? 0 : std::numeric_limits<PetscReal>::infinity())
                      : std::numeric_limits<double>::epsilon() * norm / bnorm;
    PetscFunctionReturn(PETSC_SUCCESS);
}
} // namespace chipcae::solvers::fvm::detail
