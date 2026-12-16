#include "fvm_test_util.hpp"
#include "residual_dd.hpp"

#include <bit>
#include <cstdint>
#include <iomanip>

namespace {
namespace detail = chipcae::solvers::fvm::detail;
using fvm_test::require;
void check(PetscErrorCode code) {
    require(code == PETSC_SUCCESS, "PETSc helper test operation failed");
}
void exact_and_floor() {
    constexpr PetscInt n = 16;
    detail::Matrix A;
    detail::Vector b, r;
    check(MatCreateAIJ(
        PETSC_COMM_WORLD, PETSC_DECIDE, PETSC_DECIDE, n, n, n, nullptr, n, nullptr, &A.value));
    check(MatCreateVecs(A.value, nullptr, &b.value));
    check(VecDuplicate(b.value, &r.value));
    std::array<PetscScalar, n> x{};
    std::array<std::int64_t, n> oracle{};
    std::array<double, n> row_sums{};
    for (PetscInt j = 0; j < n; ++j)
        x[j] = (j % 2 ? -1 : 1) * (524287 - j * 31);
    PetscInt lo = 0, hi = 0;
    check(MatGetOwnershipRange(A.value, &lo, &hi));
    // Dense bounded integer rows also exercise remote columns in MPI executions.
    for (PetscInt i = 0; i < n; ++i) {
        const std::int64_t load = 131071 - i * 101;
        oracle[i] = load;
        for (PetscInt j = 0; j < n; ++j) {
            const std::int64_t a =
                (i + j) % 3 ? 262139 - i * 13 - j * 17 : -524269 + i * 19 + j * 11;
            oracle[i] -= a * static_cast<std::int64_t>(x[j]);
            row_sums[i] += std::abs(static_cast<double>(a)) * std::abs(x[j]);
            if (i >= lo && i < hi)
                check(MatSetValue(A.value, i, j, static_cast<double>(a), INSERT_VALUES));
        }
        if (i >= lo && i < hi)
            check(VecSetValue(b.value, i, static_cast<double>(load), INSERT_VALUES));
    }
    check(MatAssemblyBegin(A.value, MAT_FINAL_ASSEMBLY));
    check(MatAssemblyEnd(A.value, MAT_FINAL_ASSEMBLY));
    check(VecAssemblyBegin(b.value));
    check(VecAssemblyEnd(b.value));
    check(detail::residual_dd(A.value, b.value, x.data(), r.value));
    detail::ReadArray values(r.value);
    check(values.get());
    bool exact = true;
    for (PetscInt i = lo; i < hi; ++i)
        exact &= std::bit_cast<std::uint64_t>(values.values[i - lo]) ==
                 std::bit_cast<std::uint64_t>(static_cast<double>(oracle[i]));
    check(values.restore());
    require(exact, "integer residual must match int64 oracle bits");
    double square_sum = 0;
    for (auto sum : row_sums)
        square_sum += sum * sum;
    PetscReal bnorm = 0, actual = 0;
    check(VecNorm(b.value, NORM_2, &bnorm));
    check(detail::floor_rel(A.value, x.data(), bnorm, &actual));
    const auto eps = std::numeric_limits<double>::epsilon();
    const double expected = eps * std::sqrt(square_sum) / bnorm;
    require(std::abs(actual - expected) <= 4 * eps * std::abs(expected),
            "floor must match independent epsilon*norm(abs(A)*abs(x))/bnorm formula");
}
void cancellation(bool product_case) {
    detail::Matrix A;
    detail::Vector b, r, naive, xvec;
    check(MatCreateAIJ(
        PETSC_COMM_WORLD, PETSC_DECIDE, PETSC_DECIDE, 3, 3, 3, nullptr, 3, nullptr, &A.value));
    check(MatCreateVecs(A.value, &xvec.value, &b.value));
    check(VecDuplicate(b.value, &r.value));
    check(VecDuplicate(b.value, &naive.value));
    const std::array<PetscScalar, 3> x =
        product_case ? std::array<PetscScalar, 3>{1 - std::ldexp(1., -27), 0, 0}
                     : std::array<PetscScalar, 3>{1, std::ldexp(1., -60), 1};
    const std::array<PetscScalar, 3> a =
        product_case ? std::array<PetscScalar, 3>{1 + std::ldexp(1., -27), 0, 0}
                     : std::array<PetscScalar, 3>{1, 1, -1};
    PetscInt lo = 0, hi = 0;
    check(MatGetOwnershipRange(A.value, &lo, &hi));
    for (PetscInt i = lo; i < hi; ++i) {
        for (PetscInt j = 0; j < 3; ++j)
            check(MatSetValue(A.value, i, j, a[j], INSERT_VALUES));
        check(VecSetValue(b.value, i, product_case ? 1 : 0, INSERT_VALUES));
        check(VecSetValue(xvec.value, i, x[i], INSERT_VALUES));
    }
    check(MatAssemblyBegin(A.value, MAT_FINAL_ASSEMBLY));
    check(MatAssemblyEnd(A.value, MAT_FINAL_ASSEMBLY));
    check(VecAssemblyBegin(b.value));
    check(VecAssemblyEnd(b.value));
    check(VecAssemblyBegin(xvec.value));
    check(VecAssemblyEnd(xvec.value));
    check(detail::residual_dd(A.value, b.value, x.data(), r.value));
    check(MatMult(A.value, xvec.value, naive.value));
    check(VecAYPX(naive.value, -1, b.value));
    detail::ReadArray values(r.value), ordinary(naive.value);
    check(values.get());
    check(ordinary.get());
    const double expected = product_case ? std::ldexp(1., -54) : -std::ldexp(1., -60);
    bool exact = true;
    for (PetscInt i = lo; i < hi; ++i) {
        exact &= std::bit_cast<std::uint64_t>(values.values[i - lo]) ==
                 std::bit_cast<std::uint64_t>(expected);
        std::cout << std::setprecision(17) << "measured product_case=" << product_case
                  << " ordinary_double=" << ordinary.values[i - lo]
                  << " dd=" << values.values[i - lo] << '\n';
    }
    check(ordinary.restore());
    check(values.restore());
    require(exact, "Dot2 must retain both product and addition errors exactly");
}
} // namespace
int main(int argc, char** argv) {
    fvm_test::PetscSession petsc(argc, argv);
    fvm_test::Suite suite;
    suite.run("dd-residual-exact and floor-rel-formula", exact_and_floor);
    suite.run("dd-cancellation-addition", [] { cancellation(false); });
    suite.run("dd-cancellation-product", [] { cancellation(true); });
    return suite.finish();
}
