#include "colgmg_highar.hpp"

#include "batched_dense_lu.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <limits>
#include <memory>
#include <petscblaslapack.h>
#include <sys/resource.h>
#include <type_traits>
#include <utility>

static_assert(std::is_same_v<PetscScalar, double>);

namespace chipcae::fem::detail {
namespace {
using Clock = std::chrono::steady_clock;
constexpr double residual_gate = 1e-12;
constexpr PetscInt iteration_budget = 1000;

void check(PetscErrorCode code) {
    if (code) {
        const char* message = nullptr;
        PetscErrorMessage(code, &message, nullptr);
        throw std::runtime_error(std::string("colgmg_highar: PETSc: ") +
                                 (message ? message : "unknown error"));
    }
}

[[noreturn]] void unsupported(const std::string& message) {
    throw ColgmgHighArUnsupported("colgmg_highar: " + message);
}

template <class To, class From>
To index_cast(From value) {
    if (!std::in_range<To>(value))
        unsupported("dimension overflow");
    return static_cast<To>(value);
}

struct Vector {
    Vec value = nullptr;
    Vector() = default;
    Vector(const Vector&) = delete;
    Vector& operator=(const Vector&) = delete;
    ~Vector() { VecDestroy(&value); }
};

struct Columns {
    PetscInt rows = 0;
    std::vector<std::vector<PetscInt>> nodes;
    std::vector<bool> essential;
};

Columns validate(const ColgmgHighArInput& in) {
    if (!in.A)
        unsupported("A is null");
    int comm_size = 0;
    if (MPI_Comm_size(PetscObjectComm(reinterpret_cast<PetscObject>(in.A)), &comm_size) !=
        MPI_SUCCESS)
        throw std::runtime_error("colgmg_highar: A communicator error");
    PetscBool aij = PETSC_FALSE;
    check(PetscObjectBaseTypeCompare(reinterpret_cast<PetscObject>(in.A), MATSEQAIJ, &aij));
    if (comm_size != 1 || !aij)
        unsupported("A must be serial AIJ");
    Columns result;
    PetscInt width = 0;
    check(MatGetSize(in.A, &result.rows, &width));
    if (result.rows <= 0 || result.rows != width || result.rows % 3 != 0)
        unsupported("A must be nonempty square with rows=3*nodes");
    const auto n = static_cast<std::size_t>(result.rows / 3);
    if (in.column_id.size() != n)
        unsupported("column_id length must equal A rows/3 and be positive");
    for (const auto& [field, coordinates] :
         {std::pair{"x", &in.x}, std::pair{"y", &in.y}, std::pair{"z", &in.z}}) {
        if (coordinates->size() != n)
            unsupported(std::string(field) + " length must equal A rows/3");
        if (!std::all_of(coordinates->begin(), coordinates->end(), [](double v) {
                return std::isfinite(v);
            }))
            unsupported(std::string(field) + " contains nonfinite coordinates");
    }
    if (in.essential_dofs.size() != 6)
        unsupported("essential_dofs must contain exactly six indices");
    result.essential.resize(static_cast<std::size_t>(result.rows), false);
    for (const auto dof : in.essential_dofs) {
        if (dof < 0 || dof >= result.rows || result.essential[dof])
            unsupported("essential_dofs contains duplicate or out-of-range index");
        result.essential[dof] = true;
    }
    int max_id = -1;
    for (const int id : in.column_id) {
        if (id < 0 || static_cast<std::size_t>(id) >= n)
            unsupported("column_id must be nonnegative and contiguous from zero");
        max_id = std::max(max_id, id);
    }
    result.nodes.resize(static_cast<std::size_t>(max_id) + 1);
    for (std::size_t i = 0; i < n; ++i)
        result.nodes[in.column_id[i]].push_back(index_cast<PetscInt>(i));
    for (const auto& nodes : result.nodes) {
        if (nodes.empty())
            unsupported("column_id has an empty aggregate");
        const auto first = nodes.front();
        std::size_t free_nodes = 0;
        double min_free_z = std::numeric_limits<double>::infinity();
        double max_free_z = -std::numeric_limits<double>::infinity();
        for (const auto node : nodes) {
            // Cartesian coordinate maps can differ by roundoff.
            for (const auto& [field, coordinates] : {std::pair{"x", &in.x}, std::pair{"y", &in.y}})
                if (std::abs((*coordinates)[node] - (*coordinates)[first]) >
                    1e-12 * std::max(1.0, std::abs((*coordinates)[first])))
                    unsupported(std::string(field) + " is inconsistent within column_id");
            if (!result.essential[3 * node] && !result.essential[3 * node + 1] &&
                !result.essential[3 * node + 2]) {
                ++free_nodes;
                min_free_z = std::min(min_free_z, in.z[node]);
                max_free_z = std::max(max_free_z, in.z[node]);
            }
        }
        const std::size_t required = nodes.size() == 1 ? 1 : 2;
        if (free_nodes < required || (required == 2 && !(max_free_z > min_free_z)))
            unsupported("column_id has insufficient fully free-node support");
    }
    return result;
}

// Householder QR of the unmasked geometric modes, in column-major storage.
std::vector<double> modes(const ColgmgHighArInput& in, const std::vector<PetscInt>& nodes) {
    const auto m = index_cast<PetscBLASInt>(3 * nodes.size());
    const PetscBLASInt rank = nodes.size() == 1 ? 3 : 5;
    std::vector<double> q(static_cast<std::size_t>(m) * rank, 0);
    double center = 0;
    for (const auto node : nodes)
        center += in.z[node] / static_cast<double>(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        for (std::size_t c = 0; c < 3; ++c)
            q[c * m + 3 * i + c] = 1;
        if (rank == 5) {
            const double z = in.z[nodes[i]] - center;
            if (!std::isfinite(z))
                unsupported("z range overflows column_id modes");
            q[3 * m + 3 * i + 1] = -z;
            q[4 * m + 3 * i] = z;
        }
    }
    std::array<double, 5> tau{};
    PetscBLASInt info = 0, lwork = -1;
    double workspace = 0;
    LAPACKgeqrf_(&m, &rank, q.data(), &m, tau.data(), &workspace, &lwork, &info);
    if (info != 0 || !std::isfinite(workspace) || workspace < 1 ||
        workspace > std::numeric_limits<PetscBLASInt>::max())
        throw std::runtime_error("colgmg_highar: QR workspace query failed");
    lwork = static_cast<PetscBLASInt>(workspace);
    std::vector<double> work(static_cast<std::size_t>(lwork));
    LAPACKgeqrf_(&m, &rank, q.data(), &m, tau.data(), work.data(), &lwork, &info);
    if (info != 0)
        throw std::runtime_error("colgmg_highar: QR failed");
    double max_diagonal = 0;
    for (PetscBLASInt j = 0; j < rank; ++j)
        max_diagonal = std::max(max_diagonal, std::abs(q[j * m + j]));
    for (PetscBLASInt j = 0; j < rank; ++j)
        if (!std::isfinite(q[j * m + j]) || std::abs(q[j * m + j]) <= 1e-12 * max_diagonal)
            unsupported("column_id has degenerate QR modes");
    // ORGQR needs at least rank workspace; GEQRF's queried optimum meets that bound.
    LAPACKorgqr_(&m, &rank, &rank, q.data(), &m, tau.data(), work.data(), &lwork, &info);
    if (info != 0)
        throw std::runtime_error("colgmg_highar: orthogonal basis generation failed");
    return q;
}

struct ColumnBlocks {
    BatchedDenseLU factors;
    std::vector<PetscInt> gather;
    std::vector<double> scratch;
    std::exception_ptr failure;
    double flops = 0;

    ColumnBlocks(const ColgmgHighArInput& in, const Columns& columns) {
        std::vector<std::int64_t> first;
        std::vector<int> sizes;
        std::vector<PetscInt> local(static_cast<std::size_t>(columns.rows));
        gather.reserve(local.size());
        for (const auto& nodes : columns.nodes) {
            first.push_back(index_cast<std::int64_t>(gather.size()));
            sizes.push_back(index_cast<int>(3 * nodes.size()));
            PetscInt offset = 0;
            for (const auto node : nodes)
                for (PetscInt c = 0; c < 3; ++c) {
                    const PetscInt row = 3 * node + c;
                    local[row] = offset++;
                    gather.push_back(row);
                }
        }
        factors.resize(std::move(first), std::move(sizes));
        scratch.resize(gather.size());
        for (std::size_t c = 0; c < factors.blocks(); ++c) {
            const auto n = factors.size(c);
            auto* block = factors.block(c);
            const auto start = static_cast<std::size_t>(factors.first(c));
            for (int r = 0; r < n; ++r) {
                const auto row = gather[start + r];
                PetscInt nnz = 0;
                const PetscInt* indices = nullptr;
                const PetscScalar* values = nullptr;
                check(MatGetRow(in.A, row, &nnz, &indices, &values));
                for (PetscInt j = 0; j < nnz; ++j)
                    if (in.column_id[indices[j] / 3] == static_cast<int>(c))
                        block[static_cast<std::size_t>(local[indices[j]]) * n + r] = values[j];
                check(MatRestoreRow(in.A, row, &nnz, &indices, &values));
            }
            flops += 2.0 * n * n;
        }
        const auto failed = factors.factor();
        if (failed >= 0)
            throw std::runtime_error("colgmg_highar: singular column block " +
                                     std::to_string(failed));
    }

    void apply(Vec rhs, Vec solution) {
        const PetscScalar* input = nullptr;
        check(VecGetArrayRead(rhs, &input));
        for (std::size_t i = 0; i < gather.size(); ++i)
            scratch[i] = input[gather[i]];
        check(VecRestoreArrayRead(rhs, &input));
        if (!factors.solve(scratch.data()))
            throw std::runtime_error("colgmg_highar: column block solve failed");
        // PCSHELL overwrites the correction; Chebyshev updates its own iterate.
        check(VecSet(solution, 0));
        PetscScalar* output = nullptr;
        check(VecGetArray(solution, &output));
        for (std::size_t i = 0; i < gather.size(); ++i)
            output[gather[i]] = scratch[i];
        check(VecRestoreArray(solution, &output));
        check(PetscLogFlops(flops));
    }
};

PetscErrorCode apply_blocks(PC pc, Vec rhs, Vec solution) noexcept {
    ColumnBlocks* blocks = nullptr;
    const auto code = PCShellGetContext(pc, &blocks);
    if (code)
        return code;
    try {
        blocks->apply(rhs, solution);
        return 0;
    } catch (...) {
        blocks->failure = std::current_exception();
        return PETSC_ERR_LIB;
    }
}

PetscErrorCode destroy_blocks(PC pc) noexcept {
    ColumnBlocks* blocks = nullptr;
    const auto code = PCShellGetContext(pc, &blocks);
    if (code)
        return code;
    delete blocks;
    return 0;
}

void checked_solver(KSP ksp, PetscErrorCode code) {
    if (code) {
        PC mg = nullptr, shell = nullptr;
        KSP smoother = nullptr;
        check(KSPGetPC(ksp, &mg));
        check(PCMGGetSmoother(mg, 1, &smoother));
        check(KSPGetPC(smoother, &shell));
        ColumnBlocks* blocks = nullptr;
        check(PCShellGetContext(shell, &blocks));
        if (blocks && blocks->failure)
            std::rethrow_exception(blocks->failure);
        check(code);
    }
}

double configure(KSP ksp,
                 const ColgmgHighArInput& in,
                 ColgmgHighArHierarchy& h,
                 const ColgmgHighArOptions& opt) {
    const auto columns = validate(in);
    if (!ksp || !h.P || !h.A_c)
        unsupported("KSP and hierarchy P/A_c must be nonnull");
    if (opt.chebyshev_degree <= 0 || opt.max_restarts < 0 || opt.max_restarts > 3)
        unsupported("options chebyshev_degree/max_restarts out of range");
    PetscInt rows = 0, coarse_n = 0;
    check(MatGetSize(h.P, &rows, &coarse_n));
    PetscInt ac_rows = 0, ac_cols = 0;
    check(MatGetSize(h.A_c, &ac_rows, &ac_cols));
    if (rows != columns.rows || coarse_n != ac_rows || ac_rows != ac_cols)
        unsupported("hierarchy P/A_c dimensions do not match A");
    auto blocks = std::make_unique<ColumnBlocks>(in, columns);
    check(KSPSetOperators(ksp, in.A, in.A));
    check(KSPSetType(ksp, KSPCG));
    check(KSPSetNormType(ksp, KSP_NORM_UNPRECONDITIONED));
    check(KSPSetTolerances(ksp, residual_gate, 0, PETSC_DEFAULT, iteration_budget));
    PC mg = nullptr;
    check(KSPGetPC(ksp, &mg));
    // Reconfiguration releases any preceding hierarchy, factors and shell context.
    check(PCSetType(mg, PCNONE));
    check(PCSetType(mg, PCMG));
    check(PCMGSetLevels(mg, 2, nullptr));
    check(PCMGSetType(mg, PC_MG_MULTIPLICATIVE));
    check(PCMGSetCycleType(mg, PC_MG_CYCLE_V));
    check(PCMGSetGalerkin(mg, PC_MG_GALERKIN_NONE));
    check(PCMGSetOperators(mg, 1, in.A, in.A));
    check(PCMGSetOperators(mg, 0, h.A_c, h.A_c));
    check(PCMGSetInterpolation(mg, 1, h.P));
    KSP smoother = nullptr, coarse = nullptr;
    PC shell = nullptr, coarse_pc = nullptr;
    check(PCMGGetSmoother(mg, 1, &smoother));
    check(KSPSetType(smoother, KSPCHEBYSHEV));
    check(KSPSetNormType(smoother, KSP_NORM_NONE));
    check(KSPSetTolerances(
        smoother, PETSC_DEFAULT, PETSC_DEFAULT, PETSC_DEFAULT, opt.chebyshev_degree));
    check(KSPSetConvergenceTest(smoother, KSPConvergedSkip, nullptr, nullptr));
    check(KSPChebyshevEstEigSet(smoother, 0, 0.1, 0, 1.1));
    check(KSPGetPC(smoother, &shell));
    check(PCSetType(shell, PCSHELL));
    check(PCShellSetDestroy(shell, destroy_blocks));
    check(PCShellSetContext(shell, blocks.get()));
    blocks.release(); // PC owns the context, including on setup failure.
    check(PCShellSetApply(shell, apply_blocks));
    check(PCMGGetCoarseSolve(mg, &coarse));
    check(KSPSetType(coarse, KSPPREONLY));
    check(KSPSetErrorIfNotConverged(coarse, PETSC_TRUE));
    check(KSPGetPC(coarse, &coarse_pc));
    check(PCSetType(coarse_pc, PCLU));
    check(PCSetErrorIfFailure(coarse_pc, PETSC_TRUE));
    check(PCFactorSetMatSolverType(coarse_pc, MATSOLVERPETSC));
    check(PCFactorSetMatOrderingType(coarse_pc, MATORDERINGND));
    check(PCFactorSetShiftType(coarse_pc, MAT_SHIFT_NONE));
    const auto factor_begin = Clock::now();
    check(KSPSetUp(coarse));
    const double factor_seconds =
        std::chrono::duration<double>(Clock::now() - factor_begin).count();
    PCFailedReason failure = PC_NOERROR;
    check(PCGetFailedReason(coarse_pc, &failure));
    if (failure != PC_NOERROR)
        throw std::runtime_error("colgmg_highar: unshifted coarse LU failed (zero pivot)");
    checked_solver(ksp, KSPSetUp(ksp));
    return factor_seconds;
}

double peak_rss() {
    struct rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        throw std::runtime_error("colgmg_highar: getrusage failed");
#if defined(__APPLE__)
    return static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#else
    return static_cast<double>(usage.ru_maxrss) / 1024;
#endif
}

// Invalid work/digit denominators remain visibly non-passing in the record.
double ratio(double numerator, double denominator) {
    if (!std::isfinite(numerator) || !std::isfinite(denominator) || denominator <= 0)
        return std::numeric_limits<double>::infinity();
    const double value = numerator / denominator;
    return std::isfinite(value) ? value : std::numeric_limits<double>::infinity();
}
} // namespace

ColgmgHighArHierarchy::~ColgmgHighArHierarchy() {
    MatDestroy(&P);
    MatDestroy(&A_c);
}

ColgmgHighArHierarchy::ColgmgHighArHierarchy(ColgmgHighArHierarchy&& other) noexcept {
    *this = std::move(other);
}

ColgmgHighArHierarchy& ColgmgHighArHierarchy::operator=(ColgmgHighArHierarchy&& other) noexcept {
    if (this != &other) {
        MatDestroy(&P);
        MatDestroy(&A_c);
        P = std::exchange(other.P, nullptr);
        A_c = std::exchange(other.A_c, nullptr);
        n_aggregates = std::exchange(other.n_aggregates, 0);
        n_rank3_aggregates = std::exchange(other.n_rank3_aggregates, 0);
        coarse_n = std::exchange(other.coarse_n, 0);
    }
    return *this;
}

ColgmgHighArHierarchy build_colgmg_highar(const ColgmgHighArInput& in) {
    const auto columns = validate(in);
    ColgmgHighArHierarchy h;
    h.n_aggregates = index_cast<PetscInt>(columns.nodes.size());
    std::vector<PetscInt> counts(static_cast<std::size_t>(columns.rows), 0);
    for (const auto& nodes : columns.nodes) {
        const PetscInt rank = nodes.size() == 1 ? 3 : 5;
        if (rank == 3)
            ++h.n_rank3_aggregates;
        if (h.coarse_n > std::numeric_limits<PetscInt>::max() - rank - 6)
            unsupported("column_id coarse dimension overflow");
        h.coarse_n += rank;
        for (const auto node : nodes)
            for (PetscInt c = 0; c < 3; ++c)
                counts[3 * node + c] = columns.essential[3 * node + c] ? 1 : rank;
    }
    h.coarse_n += 6;
    check(MatCreateSeqAIJ(PETSC_COMM_SELF, columns.rows, h.coarse_n, 0, counts.data(), &h.P));
    PetscInt offset = 0;
    for (const auto& nodes : columns.nodes) {
        const PetscInt rank = nodes.size() == 1 ? 3 : 5;
        const auto q = modes(in, nodes);
        const auto m = 3 * nodes.size();
        for (std::size_t i = 0; i < nodes.size(); ++i)
            for (PetscInt c = 0; c < 3; ++c) {
                const PetscInt row = 3 * nodes[i] + c;
                if (columns.essential[row])
                    continue;
                for (PetscInt j = 0; j < rank; ++j) {
                    const double value = q[static_cast<std::size_t>(j) * m + 3 * i + c];
                    if (value != 0)
                        check(MatSetValue(h.P, row, offset + j, value, INSERT_VALUES));
                }
            }
        offset += rank;
    }
    for (PetscInt i = 0; i < 6; ++i)
        check(MatSetValue(h.P, in.essential_dofs[i], offset + i, 1, INSERT_VALUES));
    check(MatAssemblyBegin(h.P, MAT_FINAL_ASSEMBLY));
    check(MatAssemblyEnd(h.P, MAT_FINAL_ASSEMBLY));
    check(MatPtAP(in.A, h.P, MAT_INITIAL_MATRIX, PETSC_DEFAULT, &h.A_c));
    return h;
}

void setup_colgmg_highar_ksp(KSP ksp,
                             const ColgmgHighArInput& in,
                             ColgmgHighArHierarchy& h,
                             const ColgmgHighArOptions& opt) {
    configure(ksp, in, h, opt);
}

} // namespace chipcae::fem::detail

namespace chipcae::fem {

ColgmgHighArRecord solve_colgmg_highar(
    KSP ksp, Vec b, Vec x, const ColgmgHighArInput& in, const ColgmgHighArOptions& opt) {
    using namespace detail;
    const auto setup_begin = Clock::now();
    auto h = build_colgmg_highar(in);
    ColgmgHighArRecord record;
    record.coarse_n = h.coarse_n;
    if (!b || !x || b == x)
        unsupported("b/x must be nonnull distinct vectors");
    PetscInt bsize = 0, xsize = 0, rows = 0;
    check(VecGetSize(b, &bsize));
    check(VecGetSize(x, &xsize));
    check(MatGetSize(in.A, &rows, nullptr));
    if (bsize != rows || xsize != rows)
        unsupported("b/x dimensions must match A");
    record.coarse_factor_seconds = configure(ksp, in, h, opt);
    Vector residual;
    check(VecDuplicate(b, &residual.value));
    PetscReal bnorm = 0;
    check(VecNorm(b, NORM_2, &bnorm));
    if (!std::isfinite(bnorm))
        unsupported("b norm is nonfinite");
    record.setup_seconds = std::chrono::duration<double>(Clock::now() - setup_begin).count();

    PetscLogDouble flops_begin = 0, flops_end = 0;
    check(PetscGetFlops(&flops_begin));
    const auto solve_begin = Clock::now();
    PetscReal rnorm = 0;
    for (;;) {
        // Preserve caller convergence and post-solve callbacks on every segment.
        check(KSPSetType(ksp, KSPCG));
        check(KSPSetNormType(ksp, KSP_NORM_UNPRECONDITIONED));
        check(KSPSetTolerances(
            ksp, residual_gate, 0, PETSC_DEFAULT, iteration_budget - record.iterations));
        check(KSPSetInitialGuessNonzero(ksp, record.restarts ? PETSC_TRUE : PETSC_FALSE));
        checked_solver(ksp, KSPSolve(ksp, b, x));
        PetscInt iterations = 0;
        KSPConvergedReason reason;
        check(KSPGetIterationNumber(ksp, &iterations));
        check(KSPGetConvergedReason(ksp, &reason));
        record.iterations += iterations;
        record.ksp_reason = static_cast<int>(reason);
        check(MatMult(in.A, x, residual.value));
        check(VecAYPX(residual.value, -1, b));
        check(VecNorm(residual.value, NORM_2, &rnorm));
        record.true_rel_residual = (bnorm == 0 && rnorm == 0) ? 0 : ratio(rnorm, bnorm);
        if (reason <= 0 || record.true_rel_residual <= residual_gate ||
            record.iterations >= iteration_budget || record.restarts >= opt.max_restarts)
            break;
        ++record.restarts;
    }
    record.solve_seconds = std::chrono::duration<double>(Clock::now() - solve_begin).count();
    check(PetscGetFlops(&flops_end));
    record.flops_solve = flops_end - flops_begin;

    // Immediately measure WU with this solution, before diagnostic/correctness work.
    for (int i = 0; i < 3; ++i)
        check(MatMult(in.A, x, residual.value));
    std::array<double, 20> timings{};
    for (auto& timing : timings) {
        const auto begin = Clock::now();
        check(MatMult(in.A, x, residual.value));
        timing = std::chrono::duration<double>(Clock::now() - begin).count();
    }
    std::sort(timings.begin(), timings.end());
    record.wu_seconds = (timings[9] + timings[10]) / 2;
    record.converged = record.ksp_reason > 0 && record.true_rel_residual <= residual_gate &&
                       record.iterations <= iteration_budget;

    MatInfo fine_info{}, coarse_info{}, factor_info{};
    check(MatGetInfo(in.A, MAT_LOCAL, &fine_info));
    check(MatGetInfo(h.A_c, MAT_LOCAL, &coarse_info));
    record.coarse_nnz = static_cast<PetscInt>(coarse_info.nz_used);
    PC mg = nullptr, coarse_pc = nullptr;
    KSP coarse = nullptr;
    Mat factor = nullptr;
    check(KSPGetPC(ksp, &mg));
    check(PCMGGetCoarseSolve(mg, &coarse));
    check(KSPGetPC(coarse, &coarse_pc));
    check(PCFactorGetMatrix(coarse_pc, &factor));
    check(MatGetInfo(factor, MAT_LOCAL, &factor_info));
    record.coarse_factor_nnz = factor_info.nz_used;
    PetscInt nonempty = 0;
    for (PetscInt row = 0; row < rows; ++row) {
        PetscInt count = 0;
        check(MatGetRow(in.A, row, &count, nullptr, nullptr));
        if (count > 0)
            ++nonempty;
        check(MatRestoreRow(in.A, row, &count, nullptr, nullptr));
    }
    const double digits = record.true_rel_residual > 0 ? -std::log10(record.true_rel_residual)
                                                       : std::numeric_limits<double>::infinity();
    record.wu_per_digit = ratio(record.solve_seconds, record.wu_seconds * digits);
    record.e_count = ratio(record.flops_solve, (2 * fine_info.nz_used - nonempty) * digits);
    // WU used the residual vector as output; restore b-Ax for diagnostics.
    check(MatMult(in.A, x, residual.value));
    check(VecAYPX(residual.value, -1, b));
    PetscReal anorm = 0, xinf = 0, binf = 0, rinf = 0;
    check(MatNorm(in.A, NORM_INFINITY, &anorm));
    check(VecNorm(x, NORM_INFINITY, &xinf));
    check(VecNorm(b, NORM_INFINITY, &binf));
    check(VecNorm(residual.value, NORM_INFINITY, &rinf));
    record.omega_inf =
        (anorm * xinf + binf == 0 && rinf == 0) ? 0 : ratio(rinf, anorm * xinf + binf);
    record.floor_theory =
        (binf == 0 && anorm * xinf == 0) ? 0 : ratio(std::ldexp(1.0, -53) * anorm * xinf, binf);
    record.peak_rss_mib = peak_rss();
    return record;
}

} // namespace chipcae::fem
