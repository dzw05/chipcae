#include "vem_prism.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <map>
#include <memory>
#include <petscksp.h>
#include <petscmat.h>
#include <petscvec.h>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace chipcae::fem::detail {
namespace {

// 1e-10 left the bimaterial traction 2.1e-9 relative, just above the
// pre-declared 1e-9 door; 1e-12 still left the Q2 side at 1.25e-9.
// The true-residual ceiling stays 1e-7 (R5).
constexpr double kCGRelativeTolerance = 1e-14;
constexpr int kCGMaxIterations = 1000;
constexpr double kTrueResidualTolerance = 1e-7;
constexpr double kMasterSpacingTolerance = 1e-14;
constexpr double kConstraintRankTolerance = 1e-8;
constexpr double kModeTolerance = 1e-12;
constexpr double kIdentityTolerance = 1e-14;
// GAMG receives the six exact rigid modes of the unconstrained elasticity
// operator.  Verify that each mode really is in that null space instead of
// testing kinked, essential-zeroed fields against the constrained SPD matrix.
//
// The old kNearNullResidualGate = 0.5 multiplied the matrix scale and accepted
// high-energy non-modes: on unconstrained single elements the values-only
// gradient produced ||H m|| / ||m|| ~ 1e9 (relative operator residual ~1.8).
// A true rigid residual is ~1e-16 relative to the operator, so a 1e-8 gate is
// still eight orders of magnitude above the measured kernel residual while
// rejecting those spurious modes by many orders.
constexpr double kRigidModeGate = 1e-8;

using Clock = std::chrono::steady_clock;

bool finite(double v) {
    return std::isfinite(v);
}

void check_petsc(PetscErrorCode code) {
    if (code != 0)
        throw std::runtime_error("vem/solver: PETSc error " + std::to_string(code));
}

// LAPACK dnrm2-style scaled norm: never square an extreme value first.
template <class VectorLike>
double scaled_norm(const VectorLike& v, const std::vector<int>& indices) {
    double scale = 0.0;
    for (int i : indices)
        scale = std::max(scale, std::abs(v[static_cast<std::size_t>(i)]));
    if (scale == 0.0)
        return 0.0;
    double sum = 0.0;
    for (int i : indices) {
        const double t = v[static_cast<std::size_t>(i)] / scale;
        sum += t * t;
    }
    return scale * std::sqrt(sum);
}

// P^T (K_Q2 + K_VEM) P in master space; K_Q2 may be matrix-free.
class RAPOperator : public mfem::Operator {
public:
    RAPOperator(const mfem::Operator& q2,
                const mfem::SparseMatrix& vem,
                const mfem::SparseMatrix& trace)
        : mfem::Operator(trace.Width(), trace.Width()), q2_(q2), vem_(vem), trace_(trace),
          full_in_(trace.Height()), full_mid_(trace.Height()) {}

    void Mult(const mfem::Vector& x, mfem::Vector& y) const override {
        trace_.Mult(x, full_in_);
        q2_.Mult(full_in_, full_mid_);
        vem_.AddMult(full_in_, full_mid_, 1.0);
        trace_.MultTranspose(full_mid_, y);
    }

private:
    const mfem::Operator& q2_;
    const mfem::SparseMatrix& vem_;
    const mfem::SparseMatrix& trace_;
    mutable mfem::Vector full_in_, full_mid_;
};

// Symmetric elimination: free rows see the base operator with essential
// columns zeroed, essential rows are the identity.  No penalty parameter.
class ConstrainedOperator : public mfem::Operator {
public:
    ConstrainedOperator(const mfem::Operator& base, std::vector<int> essential)
        : mfem::Operator(base.Height(), base.Width()), base_(base),
          essential_(std::move(essential)), scratch_(base.Height()) {}

    void Mult(const mfem::Vector& x, mfem::Vector& y) const override {
        for (int i = 0; i < scratch_.Size(); ++i)
            scratch_[i] = x[i];
        for (int d : essential_)
            scratch_[d] = 0.0;
        base_.Mult(scratch_, y);
        for (int d : essential_)
            y[d] = x[d];
    }

private:
    const mfem::Operator& base_;
    std::vector<int> essential_;
    mutable mfem::Vector scratch_;
};

struct ShellContext {
    const ConstrainedOperator* op = nullptr;
};

PetscErrorCode shell_mult(Mat A, Vec x, Vec y) {
    ShellContext* context = nullptr;
    MatShellGetContext(A, &context);
    const PetscScalar* x_data = nullptr;
    PetscScalar* y_data = nullptr;
    VecGetArrayRead(x, &x_data);
    VecGetArray(y, &y_data);
    const int n = context->op->Height();
    mfem::Vector in(n), out(n);
    for (int i = 0; i < n; ++i)
        in[i] = x_data[i];
    context->op->Mult(in, out);
    for (int i = 0; i < n; ++i)
        y_data[i] = out[i];
    VecRestoreArrayRead(x, &x_data);
    VecRestoreArray(y, &y_data);
    return 0;
}

Mat sparse_to_mat(const mfem::SparseMatrix& a) {
    Mat result = nullptr;
    std::vector<PetscInt> row_nnz(static_cast<std::size_t>(a.Height()));
    for (int row = 0; row < a.Height(); ++row)
        row_nnz[static_cast<std::size_t>(row)] = static_cast<PetscInt>(a.RowSize(row));
    check_petsc(
        MatCreateSeqAIJ(PETSC_COMM_SELF, a.Height(), a.Width(), 0, row_nnz.data(), &result));
    // PETSc 3.26 rejects any uncounted insertion; the MFEM row sizes above
    // are exact, and this keeps the copy robust to duplicate entries.
    check_petsc(MatSetOption(result, MAT_NEW_NONZERO_ALLOCATION_ERR, PETSC_FALSE));
    check_petsc(MatSetUp(result));
    for (int row = 0; row < a.Height(); ++row) {
        const PetscInt i = row;
        const PetscInt count = a.RowSize(row);
        if (count == 0)
            continue;
        std::vector<PetscInt> columns(static_cast<std::size_t>(count));
        for (PetscInt k = 0; k < count; ++k)
            columns[static_cast<std::size_t>(k)] = a.GetRowColumns(row)[k];
        check_petsc(MatSetValues(
            result, 1, &i, count, columns.data(), a.GetRowEntries(row), INSERT_VALUES));
    }
    check_petsc(MatAssemblyBegin(result, MAT_FINAL_ASSEMBLY));
    check_petsc(MatAssemblyEnd(result, MAT_FINAL_ASSEMBLY));
    return result;
}

// result = P^T A P, assembled as P^T (A P) with MFEM's sparse products.
mfem::SparseMatrix rap(const mfem::SparseMatrix& a, const mfem::SparseMatrix& p) {
    std::unique_ptr<mfem::SparseMatrix> ap(mfem::Mult(a, p));
    std::unique_ptr<mfem::SparseMatrix> result(mfem::TransposeMult(p, *ap));
    result->Finalize();
    return *result;
}

mfem::SparseMatrix sum_sparse(const mfem::SparseMatrix& a, const mfem::SparseMatrix& b) {
    mfem::SparseMatrix result(a.Height(), a.Width());
    for (int i = 0; i < a.Height(); ++i) {
        for (int k = 0; k < a.RowSize(i); ++k)
            result.Add(i, a.GetRowColumns(i)[k], a.GetRowEntries(i)[k]);
        for (int k = 0; k < b.RowSize(i); ++k)
            result.Add(i, b.GetRowColumns(i)[k], b.GetRowEntries(i)[k]);
    }
    result.Finalize();
    return result;
}

void eliminate(mfem::SparseMatrix& matrix, const std::vector<int>& essential) {
    // Symmetric elimination: essential rows and columns become the identity.
    // MFEM EliminateRowCol() is not used: it will not insert a missing
    // diagonal on a VEM-only RAP, and it aborts (error #2) when every master
    // DOF is essential (the zero-RHS path) even after sorting columns.
    const int n = matrix.Height();
    std::vector<unsigned char> is_essential(static_cast<std::size_t>(n), 0);
    for (int d : essential)
        is_essential[static_cast<std::size_t>(d)] = 1;
    mfem::SparseMatrix next(n, matrix.Width());
    for (int i = 0; i < n; ++i) {
        if (is_essential[static_cast<std::size_t>(i)]) {
            next.Add(i, i, 1.0);
            continue;
        }
        for (int k = 0; k < matrix.RowSize(i); ++k) {
            const int j = matrix.GetRowColumns(i)[k];
            if (!is_essential[static_cast<std::size_t>(j)])
                next.Add(i, j, matrix.GetRowEntries(i)[k]);
        }
    }
    next.Finalize(0);
    next.SortColumnIndices();
    matrix.Swap(next);
}

struct Prepared {
    int n_full = 0, n_master = 0, dim_master = 0;
    std::unique_ptr<mfem::SparseMatrix> k_full_storage; // unconstrained, explicit Q2
    std::unique_ptr<RAPOperator> k_full_shell;          // unconstrained, matrix-free Q2
    const mfem::Operator* k_full = nullptr;
    mfem::SparseMatrix h_master;                           // constrained Q1+VEM
    std::unique_ptr<mfem::SparseMatrix> k_master_explicit; // constrained Q2+VEM
    std::unique_ptr<ConstrainedOperator> k_constrained_shell;
    const mfem::Operator* k_constrained = nullptr;
    mfem::Vector f_master, u_essential, f_reduced, constrained_rhs;
    std::vector<int> essential, free_dofs;
    std::vector<mfem::Vector> rigid_modes;
    double assembly_seconds = 0.0;
};

Expected<Prepared> prepare(const HybridPrismInput& input) {
    const auto started = Clock::now();
    const auto& trace = input.trace;
    if (trace.Height() % 3 != 0 || trace.Width() % 3 != 0)
        return Error{"vem/input", "trace dimensions are not multiples of three"};
    const int n_full = trace.Height() / 3;
    const int n_master = trace.Width() / 3;
    const int dim_full = 3 * n_full;
    const int dim_master = 3 * n_master;
    if (n_full <= 0 || n_master <= 0)
        return Error{"vem/input", "empty full or master space"};
    if (input.master_vertices.size() != static_cast<std::size_t>(n_master))
        return Error{"vem/input", "master vertex count mismatch"};
    if (input.essential_dofs.size() != input.essential_values.size())
        return Error{"vem/input", "essential DOF/value length mismatch"};
    if (input.hex27_operator.Height() != dim_full || input.hex27_operator.Width() != dim_full ||
        input.hex27_lor.Height() != dim_full || input.hex27_lor.Width() != dim_full ||
        input.vem_stiffness.Height() != dim_full || input.vem_stiffness.Width() != dim_full ||
        input.hex27_thermal_load.Size() != dim_full || input.vem_thermal_load.Size() != dim_full)
        return Error{"vem/input", "operator or load dimension mismatch"};

    // Master columns must each have exactly one full-space identity row
    // (a single 1 in that column).  Masters need not be a prefix of the
    // full numbering: a 1-ulp slave inserted among later nodes would make
    // master index j and full-node index j differ, and checking row 3*j
    // would inspect a slave row.
    for (int i = 0; i < dim_full; ++i)
        if (trace.RowSize(i) == 0)
            return Error{"vem/trace", "empty trace row"};
    trace.EnsureMultTranspose();
    for (int j = 0; j < n_master; ++j) {
        for (int c = 0; c < 3; ++c) {
            const int col = 3 * j + c;
            int identity_rows = 0;
            for (int row = 0; row < dim_full; ++row) {
                const int count = trace.RowSize(row);
                const int* columns = trace.GetRowColumns(row);
                const double* values = trace.GetRowEntries(row);
                if (count != 1)
                    continue;
                if (columns[0] == col && std::abs(values[0] - 1.0) <= kIdentityTolerance)
                    ++identity_rows;
            }
            if (identity_rows < 1)
                return Error{"vem/trace", "master trace row is not the identity"};
        }
    }

    // R4 kernel fallback: two distinct master nodes within 1e-14 m.  Sorting
    // keeps this O(N log N), never O(N^2).
    std::vector<std::array<double, 3>> coordinates(input.master_vertices.begin(),
                                                   input.master_vertices.end());
    for (const auto& p : coordinates)
        if (!finite(p[0]) || !finite(p[1]) || !finite(p[2]))
            return Error{"vem/input", "non-finite master vertex"};
    // Lex order is not a nearest-neighbour order: two points 1 ulp apart
    // in x can have other masters between them in y or z.  After sorting,
    // only pairs with |dx| <= 1e-14 need a full distance check.
    std::sort(coordinates.begin(), coordinates.end());
    for (std::size_t i = 1; i < coordinates.size(); ++i) {
        for (std::size_t j = i; j-- > 0;) {
            const double dx = coordinates[i][0] - coordinates[j][0];
            if (dx > kMasterSpacingTolerance)
                break;
            const double dy = coordinates[i][1] - coordinates[j][1];
            const double dz = coordinates[i][2] - coordinates[j][2];
            if (std::sqrt(dx * dx + dy * dy + dz * dz) <= kMasterSpacingTolerance)
                return Error{"vem/trace", "two master nodes coincide within 1e-14 m"};
        }
    }

    if (input.hex27_lor.NumNonZeroElems() == 0 && input.vem_stiffness.NumNonZeroElems() == 0)
        return Error{"vem/input", "both the regular and VEM regions are empty"};

    Prepared out;
    out.n_full = n_full;
    out.n_master = n_master;
    out.dim_master = dim_master;

    std::vector<bool> seen(static_cast<std::size_t>(dim_master), false);
    for (std::size_t i = 0; i < input.essential_dofs.size(); ++i) {
        const int d = input.essential_dofs[i];
        if (d < 0 || d >= dim_master || !finite(input.essential_values[i]))
            return Error{"vem/input", "illegal essential DOF or value"};
        if (seen[static_cast<std::size_t>(d)])
            return Error{"vem/input", "duplicate essential DOF"};
        seen[static_cast<std::size_t>(d)] = true;
    }
    out.essential.assign(input.essential_dofs.begin(), input.essential_dofs.end());
    out.u_essential.SetSize(dim_master);
    out.u_essential = 0.0;
    for (std::size_t i = 0; i < out.essential.size(); ++i)
        out.u_essential[out.essential[i]] = input.essential_values[i];
    for (int i = 0; i < dim_master; ++i)
        if (!seen[static_cast<std::size_t>(i)])
            out.free_dofs.push_back(i);

    // Six rigid modes: three translations, three rotations about the master
    // centroid.  Their restriction to the essential DOFs must have full rank.
    std::array<double, 3> centre{0.0, 0.0, 0.0};
    for (const auto& p : input.master_vertices)
        for (int c = 0; c < 3; ++c)
            centre[static_cast<std::size_t>(c)] +=
                p[static_cast<std::size_t>(c)] / static_cast<double>(n_master);
    std::vector<std::vector<double>> modes(6, std::vector<double>(dim_master, 0.0));
    for (int j = 0; j < n_master; ++j) {
        const auto& p = input.master_vertices[static_cast<std::size_t>(j)];
        const double x = p[0] - centre[0], y = p[1] - centre[1], z = p[2] - centre[2];
        modes[0][static_cast<std::size_t>(3 * j + 0)] = 1.0;
        modes[1][static_cast<std::size_t>(3 * j + 1)] = 1.0;
        modes[2][static_cast<std::size_t>(3 * j + 2)] = 1.0;
        modes[3][static_cast<std::size_t>(3 * j + 0)] = -y;
        modes[3][static_cast<std::size_t>(3 * j + 1)] = x;
        modes[4][static_cast<std::size_t>(3 * j + 1)] = -z;
        modes[4][static_cast<std::size_t>(3 * j + 2)] = y;
        modes[5][static_cast<std::size_t>(3 * j + 0)] = z;
        modes[5][static_cast<std::size_t>(3 * j + 2)] = -x;
    }
    for (auto& mode : modes) {
        double largest = 0.0;
        for (double v : mode)
            largest = std::max(largest, std::abs(v));
        if (largest <= kModeTolerance)
            return Error{"vem/constraints", "degenerate rigid body mode"};
        for (double& v : mode)
            v /= largest;
    }
    std::vector<std::vector<double>> basis;
    for (const auto& mode : modes) {
        std::vector<double> row(mode.size(), 0.0);
        for (int d : out.essential)
            row[static_cast<std::size_t>(d)] = mode[static_cast<std::size_t>(d)];
        for (const auto& b : basis) {
            double dot = 0.0;
            for (std::size_t i = 0; i < row.size(); ++i)
                dot += row[i] * b[i];
            for (std::size_t i = 0; i < row.size(); ++i)
                row[i] -= dot * b[i];
        }
        const double norm = scaled_norm(row, out.essential);
        if (norm > kConstraintRankTolerance) {
            for (double& v : row)
                v /= norm;
            basis.push_back(std::move(row));
        }
    }
    if (basis.size() < 6)
        return Error{"vem/constraints", "essential DOFs leave a rigid body mode unconstrained"};

    std::vector<int> all_master_dofs(static_cast<std::size_t>(dim_master));
    for (int i = 0; i < dim_master; ++i)
        all_master_dofs[static_cast<std::size_t>(i)] = i;

    // Build the unconstrained operator first.  Its null space is exactly the
    // six rigid fields, so it is the operator against which they must be
    // checked; the constrained operator is SPD and has no rigid kernel once
    // the essential DOFs are fixed.
    const auto* explicit_q2 = dynamic_cast<const mfem::SparseMatrix*>(&input.hex27_operator);
    if (explicit_q2 != nullptr) {
        mfem::SparseMatrix k_full = sum_sparse(*explicit_q2, input.vem_stiffness);
        out.k_full_storage = std::make_unique<mfem::SparseMatrix>(rap(k_full, trace));
        out.k_full = out.k_full_storage.get();
        out.k_master_explicit = std::make_unique<mfem::SparseMatrix>(*out.k_full_storage);
        eliminate(*out.k_master_explicit, out.essential);
        out.k_constrained = out.k_master_explicit.get();
    } else {
        out.k_full_shell =
            std::make_unique<RAPOperator>(input.hex27_operator, input.vem_stiffness, trace);
        out.k_full = out.k_full_shell.get();
        out.k_constrained_shell = std::make_unique<ConstrainedOperator>(*out.k_full, out.essential);
        out.k_constrained = out.k_constrained_shell.get();
    }

    // Operator norm scale from a deterministic non-rigid probe field.  A
    // vector of ones cannot be used here: translations are an exact null
    // space, so K * 1 vanishes.
    mfem::Vector probe(dim_master), probe_response(dim_master);
    for (int i = 0; i < dim_master; ++i)
        probe[i] = std::sin(0.37 * static_cast<double>(i) + 0.11);
    out.k_full->Mult(probe, probe_response);
    const double operator_scale =
        scaled_norm(probe_response, all_master_dofs) / scaled_norm(probe, all_master_dofs);
    if (!(operator_scale > 0.0) || !finite(operator_scale))
        return Error{"vem/solver", "non-finite unconstrained operator scale"};

    // Six genuine rigid-body modes for GAMG's elasticity near-null space.
    // Do not zero the essential rows: those kinked fields carry high energy
    // on the constrained matrix, and arbitrary unit free-DOF vectors are not
    // rigid modes at all.  Both would poison the AMG coarse space.
    for (const auto& mode : modes) {
        mfem::Vector vector(dim_master), response(dim_master);
        for (int i = 0; i < dim_master; ++i)
            vector[i] = mode[static_cast<std::size_t>(i)];
        out.k_full->Mult(vector, response);
        const double mode_norm = scaled_norm(vector, all_master_dofs);
        const double response_norm = scaled_norm(response, all_master_dofs);
        if (!finite(response_norm) ||
            !(response_norm <= kRigidModeGate * operator_scale * mode_norm))
            return Error{"vem/solver",
                         "rigid mode is not a null mode of the unconstrained operator"};

        // Keep GAMG's near-null vectors linearly independent.  This is a
        // change of basis within the rigid space, not a change of field.
        for (const auto& previous : out.rigid_modes) {
            double dot = 0.0;
            for (int i = 0; i < dim_master; ++i)
                dot += vector[i] * previous[i];
            for (int i = 0; i < dim_master; ++i)
                vector[i] -= dot * previous[i];
        }
        const double norm = scaled_norm(vector, all_master_dofs);
        if (!(norm > kModeTolerance) || !finite(norm))
            return Error{"vem/constraints", "fewer than six independent rigid modes"};
        for (int i = 0; i < dim_master; ++i)
            vector[i] /= norm;
        out.rigid_modes.push_back(std::move(vector));
    }

    // H_master = P^T (K_Q1 + K_VEM) P, with the same symmetric elimination.
    // It is the preconditioner matrix; checking rigid modes against it would
    // be wrong because the essential rows are the identity.
    mfem::SparseMatrix h_full = sum_sparse(input.hex27_lor, input.vem_stiffness);
    out.h_master = rap(h_full, trace);
    eliminate(out.h_master, out.essential);

    mfem::Vector full_load(dim_full);
    for (int i = 0; i < dim_full; ++i)
        full_load[i] = input.hex27_thermal_load[i] + input.vem_thermal_load[i];
    out.f_master.SetSize(dim_master);
    trace.MultTranspose(full_load, out.f_master);
    mfem::Vector lifted(dim_master);
    out.k_full->Mult(out.u_essential, lifted);
    out.f_reduced.SetSize(dim_master);
    out.constrained_rhs.SetSize(dim_master);
    for (int i = 0; i < dim_master; ++i) {
        out.f_reduced[i] = 0.0;
        out.constrained_rhs[i] = out.f_master[i] - lifted[i];
    }
    for (int d : out.free_dofs)
        out.f_reduced[d] = out.constrained_rhs[d];
    for (int d : out.essential)
        out.constrained_rhs[d] = out.u_essential[d];

    out.assembly_seconds = std::chrono::duration<double>(Clock::now() - started).count();
    return std::move(out);
}

struct SolveOutcome {
    int iterations = 0;
    double amg_seconds = 0.0, solve_seconds = 0.0;
    std::string ksp_type, pc_type;
};

// Owns every PETSc object created for one KSP run so that a thrown error
// cannot leave a half-built GAMG hierarchy alive.  Destruction is in reverse
// creation order; the near-null vectors and MatNullSpace stay alive until the
// KSP (and hence GAMG) is gone.
struct PetscKspGuard {
    Mat matrix = nullptr, pmat = nullptr;
    // A shell matrix keeps the raw context pointer.  Own it here so the
    // context outlives every MatMult, KSPSetUp, KSPSolve and MatDestroy.
    std::unique_ptr<ShellContext> shell_context;
    std::vector<Vec> modes;
    MatNullSpace nullspace = nullptr;
    Vec rhs = nullptr, result = nullptr;
    KSP ksp = nullptr;

    ~PetscKspGuard() {
        if (ksp != nullptr)
            KSPDestroy(&ksp);
        if (result != nullptr)
            VecDestroy(&result);
        if (rhs != nullptr)
            VecDestroy(&rhs);
        if (pmat != nullptr)
            MatDestroy(&pmat);
        if (matrix != nullptr)
            MatDestroy(&matrix);
        if (nullspace != nullptr)
            MatNullSpaceDestroy(&nullspace);
        for (Vec& v : modes)
            VecDestroy(&v);
    }
};

SolveOutcome
run_ksp(const Prepared& prepared, mfem::Vector& solution, mfem::SparseMatrix* pmat_out) {
    SolveOutcome outcome;
    PetscBool initialized = PETSC_FALSE;
    check_petsc(PetscInitialized(&initialized));
    if (!initialized)
        check_petsc(PetscInitializeNoArguments());

    PetscKspGuard guard;
    const PetscInt n = static_cast<PetscInt>(prepared.dim_master);
    if (prepared.k_master_explicit != nullptr) {
        guard.matrix = sparse_to_mat(*prepared.k_master_explicit);
        guard.pmat = sparse_to_mat(prepared.h_master);
    } else {
        // The context is owned by the guard, hence has the same lifetime as
        // the shell matrix itself (through KSP destruction).
        guard.shell_context = std::make_unique<ShellContext>(
            ShellContext{static_cast<const ConstrainedOperator*>(prepared.k_constrained)});
        check_petsc(
            MatCreateShell(PETSC_COMM_SELF, n, n, n, n, guard.shell_context.get(), &guard.matrix));
        check_petsc(MatShellSetOperation(
            guard.matrix, MATOP_MULT, reinterpret_cast<void (*)(void)>(&shell_mult)));
        guard.pmat = sparse_to_mat(prepared.h_master);
    }
    // The preconditioner matrix is the symmetrically reduced Q1+VEM
    // auxiliary operator; advertise its symmetry to GAMG.
    check_petsc(MatSetOption(guard.pmat, MAT_SYMMETRIC, PETSC_TRUE));
    // Block size must be set before the near-null space and before PCSetUp.
    check_petsc(MatSetBlockSize(guard.matrix, 3));
    check_petsc(MatSetBlockSize(guard.pmat, 3));

    const PetscInt mode_count = static_cast<PetscInt>(prepared.rigid_modes.size());
    guard.modes.reserve(static_cast<std::size_t>(mode_count));
    for (const auto& mode : prepared.rigid_modes) {
        Vec v = nullptr;
        check_petsc(VecCreateSeq(PETSC_COMM_SELF, n, &v));
        PetscScalar* values = nullptr;
        check_petsc(VecGetArray(v, &values));
        for (PetscInt i = 0; i < n; ++i)
            values[i] = mode[static_cast<std::size_t>(i)];
        check_petsc(VecRestoreArray(v, &values));
        check_petsc(VecNormalize(v, nullptr));
        guard.modes.push_back(v);
    }
    check_petsc(MatNullSpaceCreate(
        PETSC_COMM_SELF, PETSC_FALSE, mode_count, guard.modes.data(), &guard.nullspace));
    check_petsc(MatSetNearNullSpace(guard.pmat, guard.nullspace));

    check_petsc(VecCreateSeq(PETSC_COMM_SELF, n, &guard.rhs));
    PetscScalar* rhs_values = nullptr;
    check_petsc(VecGetArray(guard.rhs, &rhs_values));
    for (PetscInt i = 0; i < n; ++i)
        rhs_values[i] = prepared.constrained_rhs[static_cast<std::size_t>(i)];
    check_petsc(VecRestoreArray(guard.rhs, &rhs_values));
    check_petsc(VecDuplicate(guard.rhs, &guard.result));
    check_petsc(VecSet(guard.result, 0.0));

    check_petsc(KSPCreate(PETSC_COMM_SELF, &guard.ksp));
    check_petsc(KSPSetOperators(guard.ksp, guard.matrix, guard.pmat));
    check_petsc(KSPSetType(guard.ksp, KSPCG));
    PC pc = nullptr;
    check_petsc(KSPGetPC(guard.ksp, &pc));
    check_petsc(PCSetType(pc, PCGAMG));
    check_petsc(PCGAMGSetGraphSymmetrize(pc, PETSC_TRUE));
    // Keep aggregation GAMG (I22 §7 name: gamg). Do not call KSPSetFromOptions
    // here: a leftover PETSC_OPTIONS in the environment would otherwise
    // change the solver. Default Chebyshev smoothers returned
    // KSP_DIVERGED_INDEFINITE_PC (reason=-8, 2 iterations) even with
    // -pc_gamg_esteig_ksp_type cg and -mg_levels_ksp_chebyshev_esteig
    // 0,0.05,0,1.1, and with MatSetBlockSize(3) set before the near-null
    // space and PCSetUp. Richardson + SOR on MG levels keeps aggregation and
    // reached KSP_CONVERGED_RTOL (reason=2, 36 iterations, rn=1.60e-10).
    check_petsc(KSPSetTolerances(guard.ksp,
                                 kCGRelativeTolerance,
                                 PETSC_DEFAULT,
                                 PETSC_DEFAULT,
                                 static_cast<PetscInt>(kCGMaxIterations)));
    const auto setup_started = Clock::now();
    check_petsc(KSPSetUp(guard.ksp));
    {
        PC pc = nullptr;
        check_petsc(KSPGetPC(guard.ksp, &pc));
        PetscInt levels = 0;
        check_petsc(PCMGGetLevels(pc, &levels));
        for (PetscInt level = 1; level < levels; ++level) {
            KSP smoother = nullptr;
            check_petsc(PCMGGetSmoother(pc, level, &smoother));
            check_petsc(KSPSetType(smoother, KSPRICHARDSON));
            PC smoother_pc = nullptr;
            check_petsc(KSPGetPC(smoother, &smoother_pc));
            check_petsc(PCSetType(smoother_pc, PCSOR));
            check_petsc(KSPSetUp(smoother));
        }
    }
    outcome.amg_seconds = std::chrono::duration<double>(Clock::now() - setup_started).count();

    const char* ksp_name = nullptr;
    const char* pc_name = nullptr;
    check_petsc(KSPGetType(guard.ksp, &ksp_name));
    check_petsc(PCGetType(pc, &pc_name));
    outcome.ksp_type = ksp_name != nullptr ? ksp_name : "";
    outcome.pc_type = pc_name != nullptr ? pc_name : "";

    // R8 hook: copy the actual preconditioner matrix, row by row, after setup.
    if (pmat_out != nullptr) {
        mfem::SparseMatrix copy(prepared.dim_master, prepared.dim_master);
        for (PetscInt i = 0; i < n; ++i) {
            PetscInt count_cols = 0;
            const PetscInt* columns = nullptr;
            const PetscScalar* values = nullptr;
            check_petsc(MatGetRow(guard.pmat, i, &count_cols, &columns, &values));
            for (PetscInt k = 0; k < count_cols; ++k)
                if (values[k] != 0.0)
                    copy.Add(static_cast<int>(i), static_cast<int>(columns[k]), values[k]);
            check_petsc(MatRestoreRow(guard.pmat, i, &count_cols, &columns, &values));
        }
        copy.Finalize();
        *pmat_out = std::move(copy);
    }

    const auto solve_started = Clock::now();
    check_petsc(KSPSolve(guard.ksp, guard.rhs, guard.result));
    outcome.solve_seconds = std::chrono::duration<double>(Clock::now() - solve_started).count();
    KSPConvergedReason reason = KSP_CONVERGED_ITERATING;
    check_petsc(KSPGetConvergedReason(guard.ksp, &reason));
    PetscInt iterations = 0;
    check_petsc(KSPGetIterationNumber(guard.ksp, &iterations));
    outcome.iterations = static_cast<int>(iterations);

    PetscScalar* data = nullptr;
    check_petsc(VecGetArray(guard.result, &data));
    solution.SetSize(prepared.dim_master);
    for (PetscInt i = 0; i < n; ++i)
        solution[static_cast<std::size_t>(i)] = data[i];
    check_petsc(VecRestoreArray(guard.result, &data));

    if (reason <= 0)
        throw std::runtime_error("vem/solver: PCG failed to converge");
    return outcome;
}

Expected<HybridPrismResult> solve_impl(const HybridPrismInput& input, HybridPrismProbe* probe) {
    auto prepared_or = prepare(input);
    if (!prepared_or)
        return prepared_or.error();
    Prepared prepared = std::move(prepared_or.value());

    bool zero_rhs = true;
    for (int i = 0; i < prepared.dim_master; ++i)
        if (prepared.f_reduced[i] != 0.0) {
            zero_rhs = false;
            break;
        }

    HybridPrismResult result;
    result.iterations = 0;
    result.near_nullspace_rank = 0;
    result.true_relative_residual = 0.0;
    result.assembly_seconds = prepared.assembly_seconds;
    result.amg_seconds = 0.0;
    result.solve_seconds = 0.0;
    result.true_residual_norm = 0.0;
    result.rhs_norm = 0.0;
    result.ksp_type = "none";
    result.pc_type = "none";

    mfem::Vector master_solution(prepared.dim_master);
    if (zero_rhs) {
        for (int i = 0; i < prepared.dim_master; ++i)
            master_solution[i] = prepared.u_essential[i];
    } else {
        mfem::SparseMatrix* probe_matrix = nullptr;
        if (probe != nullptr)
            probe_matrix = &probe->gamg_pmat.emplace();
        SolveOutcome outcome;
        try {
            outcome = run_ksp(prepared, master_solution, probe_matrix);
        } catch (...) {
            if (probe != nullptr)
                probe->gamg_pmat.reset();
            throw;
        }
        result.iterations = outcome.iterations;
        result.amg_seconds = outcome.amg_seconds;
        result.solve_seconds = outcome.solve_seconds;
        result.ksp_type = outcome.ksp_type;
        result.pc_type = outcome.pc_type;
        result.near_nullspace_rank = static_cast<int>(prepared.rigid_modes.size());

        mfem::Vector applied(prepared.dim_master);
        prepared.k_full->Mult(master_solution, applied);
        std::vector<double> residual(static_cast<std::size_t>(prepared.dim_master), 0.0);
        // master_solution already contains the essential values (the
        // eliminated system places u_ess on those rows).  The free-dof
        // residual of the unconstrained operator is (K_full u - f)_free.
        // Subtracting (f - K_full u_ess) here would double-count the lift
        // and yield a tautological ratio of 1.  Measured on the Jacobi
        // diagnostic: lift formula ratio = 1.0, (K u - f)/||f|| = 7.63e-11.
        for (int d : prepared.free_dofs)
            residual[static_cast<std::size_t>(d)] = applied[d] - prepared.f_master[d];
        const double residual_norm = scaled_norm(residual, prepared.free_dofs);
        const double rhs_norm = scaled_norm(prepared.f_reduced, prepared.free_dofs);
        result.true_residual_norm = residual_norm;
        result.rhs_norm = rhs_norm;
        if (!finite(residual_norm) || !finite(rhs_norm) ||
            !(residual_norm <= kTrueResidualTolerance * rhs_norm))
            return Error{"vem/solver", "true residual failed the multiplicative gate"};
        result.true_relative_residual = rhs_norm > 0.0 ? residual_norm / rhs_norm : 0.0;
    }

    result.displacement.SetSize(3 * prepared.n_full);
    input.trace.Mult(master_solution, result.displacement);
    return result;
}

} // namespace

Expected<HybridPrismResult> solve_hybrid_prisms(const HybridPrismInput& input) {
    try {
        return solve_impl(input, nullptr);
    } catch (const std::exception& error) {
        return Error{"vem/solver", error.what()};
    }
}

Expected<HybridPrismResult> solve_hybrid_prisms(const HybridPrismInput& input,
                                                HybridPrismProbe* probe) {
    try {
        return solve_impl(input, probe);
    } catch (const std::exception& error) {
        return Error{"vem/solver", error.what()};
    }
}

Expected<HybridPrismAuxiliary> assemble_hybrid_auxiliary(const HybridPrismInput& input) {
    try {
        auto prepared_or = prepare(input);
        if (!prepared_or)
            return prepared_or.error();
        HybridPrismAuxiliary result;
        result.h_master = prepared_or.value().h_master;
        if (prepared_or.value().k_master_explicit != nullptr)
            result.k_master = *prepared_or.value().k_master_explicit;
        return result;
    } catch (const std::exception& error) {
        return Error{"vem/solver", error.what()};
    }
}

} // namespace chipcae::fem::detail
