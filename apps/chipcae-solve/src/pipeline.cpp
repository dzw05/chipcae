#include "chipcae/io/event_log.hpp"
#include "chipcae/io/vtkhdf_results.hpp"
#include "chipcae/material/copper_laminate.hpp"
#include "chipcae/solve/case_loader.hpp"
#include "chipcae/solve/mixture.hpp"
#include "chipcae/solvers/fem/column_gmg.hpp"
#include "chipcae/solvers/fem/cut_fem.hpp"
#include "column_gmg_assembly.hpp"
#include "copper_guard.hpp"
#include "cut_convection.hpp"
#include "cut_output.hpp"
#include "direct_refine.hpp"
#include "fvm_pipeline.hpp"
#include "k1_stop.hpp"
#include "outline_contains.hpp"
#include "q2_export.hpp"
#include "sha256.hpp"
#include "supernodal_spd.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <jsoncons/json.hpp>
#include <limits>
#include <map>
#include <memory>
#include <metis.h>
#include <mfem.hpp>
#include <numeric>
#include <petscksp.h>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <yaml-cpp/yaml.h>

namespace chipcae::solve {
namespace {
using namespace mfem;
using Json = jsoncons::json;
void check(PetscErrorCode code) {
    if (code)
        throw std::runtime_error("PETSc error " + std::to_string(code));
}
// METIS nested dissection on the assembled graph. perm[new] = old.
// PETSc's built-in ND is not linked to METIS; the deps prefix always ships
// METIS 5.1, which libmfem already pulls in.
bool metis_permutation(
    int n, const int* row_ptr, const int* columns, std::vector<int>& perm, int block) {
    if (block < 1 || n % block != 0)
        block = 1;
    const int nodes = n / block;
    // Quotient graph: one vertex per block of `block` consecutive unknowns.
    // A stamp records which source node has already counted each neighbor.
    std::vector<int> stamp(static_cast<std::size_t>(nodes), -1);
    std::vector<idx_t> degree(static_cast<std::size_t>(nodes), 0);
    for (int row = 0; row < n; ++row) {
        const int node = row / block;
        for (int p = row_ptr[row]; p < row_ptr[row + 1]; ++p) {
            const int column = columns[p];
            if (column == row)
                continue;
            const int other = column / block;
            if (other == node || stamp[static_cast<std::size_t>(other)] == node)
                continue;
            stamp[static_cast<std::size_t>(other)] = node;
            ++degree[static_cast<std::size_t>(node)];
        }
    }
    std::vector<idx_t> xadj(static_cast<std::size_t>(nodes) + 1, 0);
    for (int node = 0; node < nodes; ++node)
        xadj[static_cast<std::size_t>(node) + 1] =
            xadj[static_cast<std::size_t>(node)] + degree[static_cast<std::size_t>(node)];
    std::vector<idx_t> adj(static_cast<std::size_t>(xadj.back()));
    std::fill(stamp.begin(), stamp.end(), -1);
    std::vector<idx_t> cursor = xadj;
    for (int row = 0; row < n; ++row) {
        const int node = row / block;
        for (int p = row_ptr[row]; p < row_ptr[row + 1]; ++p) {
            const int column = columns[p];
            if (column == row)
                continue;
            const int other = column / block;
            if (other == node || stamp[static_cast<std::size_t>(other)] == node)
                continue;
            stamp[static_cast<std::size_t>(other)] = node;
            adj[static_cast<std::size_t>(cursor[static_cast<std::size_t>(node)]++)] = other;
        }
    }
    idx_t nvtxs = nodes;
    idx_t options[METIS_NOPTIONS];
    METIS_SetDefaultOptions(options);
    options[METIS_OPTION_SEED] = 0;
    options[METIS_OPTION_NUMBERING] = 0;
    std::vector<idx_t> forward(static_cast<std::size_t>(nodes)),
        inverse(static_cast<std::size_t>(nodes));
    if (METIS_NodeND(
            &nvtxs, xadj.data(), adj.data(), nullptr, options, forward.data(), inverse.data()) !=
        METIS_OK)
        return false;
    // METIS: A'[i] = A[perm[i]], so perm[new] = old. That is the vector this
    // factorization applies. iperm is the opposite map and is not an ordering.
    perm.resize(static_cast<std::size_t>(n));
    for (int node = 0; node < nodes; ++node) {
        const int old_node = static_cast<int>(forward[static_cast<std::size_t>(node)]);
        for (int component = 0; component < block; ++component)
            perm[static_cast<std::size_t>(node * block + component)] = old_node * block + component;
    }
    return true;
}
// Element (and ghost-face) coupling of a vector H1 space, expanded from the
// scalar node graph so each row's columns are sorted. The arrays must outlive
// the BilinearForm that wraps them.
void vector_element_pattern(const FiniteElementSpace& space,
                            const std::set<std::pair<int, int>>* ghost_faces,
                            std::vector<int>& rows,
                            std::vector<int>& columns) {
    const int nodes = space.GetNDofs();
    const int components = space.GetVDim();
    std::vector<int> count(static_cast<std::size_t>(nodes), 0);
    Array<int> dofs, neighbor;
    DofTransformation transform;
    auto normalize = [](Array<int>& values) {
        for (int i = 0; i < values.Size(); ++i)
            if (values[i] < 0)
                values[i] = -1 - values[i];
    };
    auto accumulate = [&](const int* local, int size) {
        for (int i = 0; i < size; ++i)
            count[static_cast<std::size_t>(local[i])] += size;
    };
    for (int element = 0; element < space.GetNE(); ++element) {
        space.GetElementDofs(element, dofs, transform);
        normalize(dofs);
        accumulate(dofs.GetData(), dofs.Size());
    }
    std::vector<int> combined;
    if (ghost_faces)
        for (const auto& face : *ghost_faces) {
            space.GetElementDofs(face.first, dofs, transform);
            space.GetElementDofs(face.second, neighbor, transform);
            normalize(dofs);
            normalize(neighbor);
            combined.clear();
            combined.insert(combined.end(), dofs.begin(), dofs.end());
            combined.insert(combined.end(), neighbor.begin(), neighbor.end());
            accumulate(combined.data(), static_cast<int>(combined.size()));
        }
    std::vector<int> start(static_cast<std::size_t>(nodes) + 1, 0);
    for (int node = 0; node < nodes; ++node)
        start[static_cast<std::size_t>(node) + 1] =
            start[static_cast<std::size_t>(node)] + count[static_cast<std::size_t>(node)];
    std::vector<int> cursor = start;
    std::vector<int> unsorted(static_cast<std::size_t>(start.back()));
    auto scatter = [&](const int* local, int size) {
        for (int i = 0; i < size; ++i)
            for (int j = 0; j < size; ++j)
                unsorted[static_cast<std::size_t>(cursor[static_cast<std::size_t>(local[i])]++)] =
                    local[j];
    };
    for (int element = 0; element < space.GetNE(); ++element) {
        space.GetElementDofs(element, dofs, transform);
        normalize(dofs);
        scatter(dofs.GetData(), dofs.Size());
    }
    if (ghost_faces)
        for (const auto& face : *ghost_faces) {
            space.GetElementDofs(face.first, dofs, transform);
            space.GetElementDofs(face.second, neighbor, transform);
            normalize(dofs);
            normalize(neighbor);
            combined.clear();
            combined.insert(combined.end(), dofs.begin(), dofs.end());
            combined.insert(combined.end(), neighbor.begin(), neighbor.end());
            scatter(combined.data(), static_cast<int>(combined.size()));
        }
    std::vector<int> scalar_columns;
    scalar_columns.reserve(unsorted.size() / 2);
    std::vector<int> scalar_rows(static_cast<std::size_t>(nodes) + 1, 0);
    for (int node = 0; node < nodes; ++node) {
        auto begin = unsorted.begin() + start[static_cast<std::size_t>(node)];
        auto end = unsorted.begin() + cursor[static_cast<std::size_t>(node)];
        std::sort(begin, end);
        end = std::unique(begin, end);
        scalar_rows[static_cast<std::size_t>(node)] = static_cast<int>(scalar_columns.size());
        scalar_columns.insert(scalar_columns.end(), begin, end);
    }
    scalar_rows[static_cast<std::size_t>(nodes)] = static_cast<int>(scalar_columns.size());
    const int size = nodes * components;
    rows.assign(static_cast<std::size_t>(size) + 1, 0);
    for (int node = 0; node < nodes; ++node) {
        const int width = (scalar_rows[static_cast<std::size_t>(node) + 1] -
                           scalar_rows[static_cast<std::size_t>(node)]) *
                          components;
        for (int component = 0; component < components; ++component)
            rows[static_cast<std::size_t>(space.DofToVDof(node, component)) + 1] = width;
    }
    for (int row = 0; row < size; ++row)
        rows[static_cast<std::size_t>(row) + 1] += rows[static_cast<std::size_t>(row)];
    columns.resize(static_cast<std::size_t>(rows.back()));
    for (int node = 0; node < nodes; ++node) {
        for (int component = 0; component < components; ++component) {
            const int row = space.DofToVDof(node, component);
            int dest = rows[static_cast<std::size_t>(row)];
            for (int index = scalar_rows[static_cast<std::size_t>(node)];
                 index < scalar_rows[static_cast<std::size_t>(node) + 1];
                 ++index)
                for (int other = 0; other < components; ++other)
                    columns[static_cast<std::size_t>(dest++)] =
                        space.DofToVDof(scalar_columns[static_cast<std::size_t>(index)], other);
            std::sort(columns.begin() + rows[static_cast<std::size_t>(row)],
                      columns.begin() + rows[static_cast<std::size_t>(row) + 1]);
        }
    }
}
// Systems at or below 8000 DOFs stay on MFEM's interior-face walk, so summation
// order and the rounded scalar-LU solution do not move. Larger systems assemble
// only the marked ghost faces; visiting every interior face dominated Q2 builds.
struct GhostAssembly {
    std::unique_ptr<fem::GhostPenalty> owned;
    fem::GhostPenalty* fast = nullptr;
};
template <class... Args>
GhostAssembly attach_ghost(BilinearForm& form, int dofs, Args&&... args) {
    GhostAssembly result;
    if (dofs > 8000) {
        result.owned = std::make_unique<fem::GhostPenalty>(std::forward<Args>(args)...);
        result.fast = result.owned.get();
    } else
        form.AddInteriorFaceIntegrator(new fem::GhostPenalty(std::forward<Args>(args)...));
    return result;
}
struct PetscSession {
    PetscSession() { check(PetscInitializeNoArguments()); }
    ~PetscSession() { PetscFinalize(); }
};
struct Direct {
    Mat mat = nullptr;
    Vec rhs = nullptr, solution = nullptr;
    KSP ksp = nullptr;
    std::uint32_t iterations = 0;
    double assembly_seconds = 0, factor_seconds = 0, refine_seconds = 0;
    RefineResult refinement;
    // Only structured (non-clipped) meshes opt in; ir stays disabled by default.
    bool k1_eligible = false;
    bool k1_ir = false;
    k1::StopStats k1_stats{};
    static bool k1_stop_mode() {
        const char* mode = std::getenv("CHIPCAE_K1_STOP");
        if (!mode || std::string(mode) == "legacy")
            return false;
        if (std::string(mode) == "ir")
            return true;
        throw std::runtime_error("CHIPCAE_K1_STOP must be unset, legacy or ir");
    }
    std::string timing_suffix() const {
        if (!k1_ir)
            return {};
        return " k1_stop=ir rel_d=" + scientific(k1_stats.rel_d) +
               " rel_e=" + scientific(k1_stats.rel_e) + " est_inf=" + scientific(k1_stats.est_inf) +
               " est_abs=" + scientific(k1_stats.est_abs) +
               " ir_corrections=" + std::to_string(k1_stats.corrections) +
               " gate=1.000e-12 atol=0 gate_precision=" + k1::kGatePrecision +
               " gate_order=csr_row residual_precision=" + k1::kResidualPrecision +
               " k1_ir_seconds=" + scientific(refine_seconds);
    }
    static std::string scientific(double value) {
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), "%.3e", value);
        return buffer;
    }
    Vector scaled_rhs, scaled_solution;
    ~Direct() {
        KSPDestroy(&ksp);
        VecDestroy(&rhs);
        VecDestroy(&solution);
        MatDestroy(&mat);
    }
    double solve(const SparseMatrix& a,
                 const Vector& b,
                 Vector& x,
                 const LinearOptions& options,
                 const std::string& name) {
        const bool ir_mode = k1_stop_mode();
        k1_ir = ir_mode && k1_eligible && name == "U" && options.preconditioner == "direct";
        const int n = a.Height();
        const auto begin = std::chrono::steady_clock::now();
        // Copy indices explicitly: MFEM int and PetscInt need not have the same width.
        std::vector<PetscInt> rows(a.GetI(), a.GetI() + n + 1);
        std::vector<PetscInt> columns(a.GetJ(), a.GetJ() + a.GetI()[n]);
        std::vector<PetscScalar> values(a.GetData(), a.GetData() + a.GetI()[n]);
        Vector diagonal(n);
        for (int i = 0; i < n; ++i) {
            double value = 0;
            for (int j = a.GetI()[i]; j < a.GetI()[i + 1]; ++j)
                if (a.GetJ()[j] == i)
                    value = a.GetData()[j];
            if (!(value > 0) || !std::isfinite(value))
                throw std::runtime_error("nonpositive system diagonal");
            diagonal[i] = std::sqrt(value);
        }
        // Symmetric basis normalization: solve D^{-1/2} A D^{-1/2} y = D^{-1/2} b,
        // recover x = D^{-1/2} y. PETSc's scalar numeric LU dominates once a Q2
        // system leaves the small-demo range (cylinder nx=8: 46131 DOFs, about
        // 10s numeric, fill only 5.6). Those systems use a supernodal Cholesky
        // in METIS nested-dissection order. Smaller systems and K1 iterative
        // refinement stay on PETSc LU, so their rounded values do not move.
        for (int i = 0; i < n; ++i)
            for (int j = a.GetI()[i]; j < a.GetI()[i + 1]; ++j)
                values[j] /= diagonal[i] * diagonal[a.GetJ()[j]];
        check(MatCreateSeqAIJ(PETSC_COMM_SELF, n, n, 0, nullptr, &mat));
        check(MatSeqAIJSetPreallocationCSR(mat, rows.data(), columns.data(), values.data()));
        assembly_seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        scaled_rhs = b;
        scaled_solution.SetSize(n);
        scaled_solution = 0.;
        for (int i = 0; i < n; ++i)
            scaled_rhs[i] /= diagonal[i];
        check(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, n, scaled_rhs.GetData(), &rhs));
        x.SetSize(n);
        x = 0.0;
        check(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, n, scaled_solution.GetData(), &solution));
        SupernodalSpd supernodal;
        bool used_super = false;
        // K1 corrections need PETSc's triangular solve. Modest systems are already
        // fast under scalar LU and must keep that rounding.
        if (!k1_ir && n > 8000) {
            std::vector<int> permutation;
            // Vector elasticity is ordered byVDIM, three unknowns per node. Nested
            // dissection on that node graph keeps each node's components together.
            const int block = name == "U" && n % 3 == 0 ? 3 : 1;
            const bool ordered =
                metis_permutation(n, rows.data(), columns.data(), permutation, block);
            if (!ordered) {
                IS row_perm = nullptr, col_perm = nullptr;
                check(MatGetOrdering(mat, MATORDERINGND, &row_perm, &col_perm));
                const PetscInt* order = nullptr;
                check(ISGetIndices(row_perm, &order));
                permutation.resize(static_cast<std::size_t>(n));
                for (int i = 0; i < n; ++i)
                    permutation[static_cast<std::size_t>(i)] = static_cast<int>(order[i]);
                check(ISRestoreIndices(row_perm, &order));
                if (col_perm != row_perm)
                    check(ISDestroy(&col_perm));
                check(ISDestroy(&row_perm));
            }
            const auto factor_begin = std::chrono::steady_clock::now();
            used_super = supernodal.factor(
                n, rows.data(), columns.data(), values.data(), permutation.data());
            factor_seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - factor_begin)
                    .count();
            if (!used_super)
                factor_seconds = 0;
        }
        auto petsc_solve = [&] {
            if (used_super) {
                supernodal.solve(scaled_rhs.GetData(), scaled_solution.GetData());
                return;
            }
            if (!ksp)
                check(KSPCreate(PETSC_COMM_SELF, &ksp));
            check(KSPSetOperators(ksp, mat, mat));
            check(KSPSetType(ksp, KSPPREONLY));
            PC pc;
            check(KSPGetPC(ksp, &pc));
            check(PCSetType(pc, PCLU));
            check(PCFactorSetMatSolverType(pc, MATSOLVERPETSC));
            check(PCFactorSetMatOrderingType(pc, MATORDERINGND));
            const auto factor_begin = std::chrono::steady_clock::now();
            check(KSPSetUp(ksp));
            factor_seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - factor_begin)
                    .count();
            scaled_solution = 0.;
            check(KSPSolve(ksp, rhs, solution));
            KSPConvergedReason reason;
            check(KSPGetConvergedReason(ksp, &reason));
            if (reason < 0)
                throw std::runtime_error("PETSc LU failed");
        };
        petsc_solve();
        KSPConvergedReason reason = KSP_CONVERGED_RTOL;
        for (int i = 0; i < n; ++i)
            x[i] = scaled_solution[i] / diagonal[i];
        const auto refine_begin = std::chrono::steady_clock::now();
        if (k1_ir) {
            k1_stats = k1::refine_mixed({n, a.GetI(), a.GetJ(), a.GetData()},
                                        b.GetData(),
                                        x.GetData(),
                                        [&](const double* residual, double* correction) {
                                            PetscScalar* rhs_data = nullptr;
                                            check(VecGetArray(rhs, &rhs_data));
                                            for (int j = 0; j < n; ++j)
                                                rhs_data[j] = residual[j] / diagonal[j];
                                            check(VecRestoreArray(rhs, &rhs_data));
                                            check(KSPSolve(ksp, rhs, solution));
                                            check(KSPGetConvergedReason(ksp, &reason));
                                            if (reason < 0)
                                                throw std::runtime_error("PETSc LU failed");
                                            for (int j = 0; j < n; ++j)
                                                correction[j] = scaled_solution[j] / diagonal[j];
                                        });
            refinement = {k1_stats.omega_inf,
                          k1_stats.eta_inf,
                          k1_stats.rel_d,
                          k1_stats.corrections + 1,
                          k1_stats.accepted};
        } else {
            refinement = refine(
                a,
                b,
                x,
                [&](const Vector& residual, Vector& correction) {
                    for (int j = 0; j < n; ++j)
                        scaled_rhs[j] = residual[j] / diagonal[j];
                    if (used_super)
                        supernodal.solve(scaled_rhs.GetData(), scaled_solution.GetData());
                    else {
                        check(KSPSolve(ksp, rhs, solution));
                        check(KSPGetConvergedReason(ksp, &reason));
                        if (reason < 0)
                            throw std::runtime_error("PETSc LU failed");
                    }
                    for (int j = 0; j < n; ++j)
                        correction[j] = scaled_solution[j] / diagonal[j];
                },
                options.rtol,
                std::min(options.max_iter, 8));
        }
        refine_seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - refine_begin).count();
        iterations = static_cast<std::uint32_t>(refinement.iterations);
        if (refinement.accepted) {
            // Keep the structured Residual event's existing normwise definition.
            // Acceptance uses rel_d in IR mode and omega in legacy mode.
            // Report the residual of the restored best x.
            Vector residual(n);
            a.Mult(x, residual);
            residual -= b;
            return residual.Norml2() / std::max(b.Norml2(), 1.0);
        }
        if (k1_ir)
            throw std::runtime_error(
                "K1 stop measure failed: rel_d=" + scientific(k1_stats.rel_d) +
                " (gate=1.000e-12, atol=0) rel_e=" + scientific(k1_stats.rel_e) + " omega=" +
                scientific(k1_stats.omega_inf) + " est_abs=" + scientific(k1_stats.est_abs) +
                " ir_corrections=" + std::to_string(k1_stats.corrections) +
                " residual_precision=" + k1::kResidualPrecision + " field=U");
        throw std::runtime_error(
            "LU refinement failed residual tolerance: omega=" + scientific(refinement.omega) +
            " (rtol=" + scientific(options.rtol) + ", eta=" + scientific(refinement.eta) +
            ", rel=" + scientific(refinement.rel) + ", iterations=" + std::to_string(iterations) +
            ", refine_seconds=" + scientific(refine_seconds) + ", field=" + name + ")");
    }
};
class ThermalForce : public LinearFormIntegrator {
    Coefficient& stress;

public:
    explicit ThermalForce(Coefficient& s) : stress(s) {}
    using LinearFormIntegrator::AssembleRHSElementVect;
    void
    AssembleRHSElementVect(const FiniteElement& el, ElementTransformation& t, Vector& v) override {
        int nd = el.GetDof();
        DenseMatrix gradient(nd, 3);
        v.SetSize(nd * 3);
        v = 0.0;
        const auto& rule =
            IntRule ? *IntRule : IntRules.Get(el.GetGeomType(), 2 * el.GetOrder() + 1);
        for (int q = 0; q < rule.GetNPoints(); ++q) {
            const auto& ip = rule.IntPoint(q);
            t.SetIntPoint(&ip);
            el.CalcPhysDShape(t, gradient);
            double w = ip.weight * t.Weight() * stress.Eval(t, ip);
            for (int c = 0; c < 3; ++c)
                for (int i = 0; i < nd; ++i)
                    v(i + c * nd) += w * gradient(i, c);
        }
    }
};
class MixtureElasticity : public BilinearFormIntegrator {
    const std::vector<Constitutive>& materials;

public:
    explicit MixtureElasticity(const std::vector<Constitutive>& values) : materials(values) {}
    void AssembleElementMatrix(const FiniteElement& el,
                               ElementTransformation& t,
                               DenseMatrix& a) override {
        int nd = el.GetDof();
        a.SetSize(3 * nd);
        a = 0.0;
        DenseMatrix d(nd, 3), B(6, 3 * nd), CB(6, 3 * nd), local(3 * nd);
        const auto& C = materials.at(t.ElementNo).C;
        const auto& rule =
            IntRule ? *IntRule : IntRules.Get(el.GetGeomType(), 2 * el.GetOrder() + 1);
        for (int q = 0; q < rule.GetNPoints(); ++q) {
            const auto& ip = rule.IntPoint(q);
            t.SetIntPoint(&ip);
            el.CalcPhysDShape(t, d);
            B = 0.0;
            for (int i = 0; i < nd; ++i) {
                B(0, i) = d(i, 0);
                B(1, i + nd) = d(i, 1);
                B(2, i + 2 * nd) = d(i, 2);
                B(3, i + nd) = d(i, 2);
                B(3, i + 2 * nd) = d(i, 1);
                B(4, i) = d(i, 2);
                B(4, i + 2 * nd) = d(i, 0);
                B(5, i) = d(i, 1);
                B(5, i + nd) = d(i, 0);
            }
            Mult(C, B, CB);
            MultAtB(B, CB, local);
            a.Add(ip.weight * t.Weight(), local);
        }
    }
};
class MixtureForce : public LinearFormIntegrator {
    const std::vector<Constitutive>& materials;
    GridFunction& temperature;
    double reference;

public:
    MixtureForce(const std::vector<Constitutive>& v, GridFunction& T, double ref)
        : materials(v), temperature(T), reference(ref) {}
    using LinearFormIntegrator::AssembleRHSElementVect;
    void
    AssembleRHSElementVect(const FiniteElement& el, ElementTransformation& t, Vector& v) override {
        int nd = el.GetDof();
        v.SetSize(3 * nd);
        v = 0.0;
        DenseMatrix d(nd, 3);
        const auto& m = materials.at(t.ElementNo);
        Vector stress(3);
        stress = 0.0;
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b)
                stress[a] += m.C(a, b) * m.alpha[b];
        const auto& rule =
            IntRule ? *IntRule : IntRules.Get(el.GetGeomType(), 2 * el.GetOrder() + 1);
        for (int q = 0; q < rule.GetNPoints(); ++q) {
            const auto& ip = rule.IntPoint(q);
            t.SetIntPoint(&ip);
            el.CalcPhysDShape(t, d);
            double w = ip.weight * t.Weight() * (temperature.GetValue(t, ip) - reference);
            for (int c = 0; c < 3; ++c)
                for (int i = 0; i < nd; ++i)
                    v[i + c * nd] += w * stress[c] * d(i, c);
        }
    }
};
class AttributeCoefficient : public Coefficient {
    std::vector<double> values;
    GridFunction* temperature;
    double reference;

public:
    AttributeCoefficient(std::vector<double> v, GridFunction* t = nullptr, double ref = 0)
        : values(std::move(v)), temperature(t), reference(ref) {}
    double Eval(ElementTransformation& t, const IntegrationPoint& ip) override {
        double v = values.at(static_cast<std::size_t>(t.Attribute - 1));
        return temperature ? v * (temperature->GetValue(t, ip) - reference) : v;
    }
};
// Repeated axis-aligned background hexes share one element matrix. Cut cells
// keep the caller-supplied rule and are never cached. The cached matrix is the
// integrator's own quadrature, so the assembled operator does not change.
class CachedHexLoad : public LinearFormIntegrator {
    ThermalForce inner_;
    Coefficient& stress_;
    struct Key {
        int attribute;
        std::uint64_t hx, hy, hz, load;
        bool operator==(const Key& other) const {
            return attribute == other.attribute && hx == other.hx && hy == other.hy &&
                   hz == other.hz && load == other.load;
        }
    };
    struct Hash {
        std::size_t operator()(const Key& key) const {
            std::size_t h = static_cast<std::size_t>(key.attribute);
            for (std::uint64_t part : {key.hx, key.hy, key.hz, key.load})
                h ^= part + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }
    };
    std::unordered_map<Key, Vector, Hash> cache_;
    static bool
    axis_aligned(ElementTransformation& transformation, double& hx, double& hy, double& hz) {
        if (transformation.GetGeometryType() != Geometry::CUBE)
            return false;
        const IntegrationPoint& center = Geometries.GetCenter(Geometry::CUBE);
        transformation.SetIntPoint(&center);
        const DenseMatrix& jacobian = transformation.Jacobian();
        const double scale = std::max(
            {std::abs(jacobian(0, 0)), std::abs(jacobian(1, 1)), std::abs(jacobian(2, 2)), 1.0});
        const double off = std::abs(jacobian(0, 1)) + std::abs(jacobian(0, 2)) +
                           std::abs(jacobian(1, 0)) + std::abs(jacobian(1, 2)) +
                           std::abs(jacobian(2, 0)) + std::abs(jacobian(2, 1));
        if (!(off <= 1e-12 * scale))
            return false;
        hx = jacobian(0, 0);
        hy = jacobian(1, 1);
        hz = jacobian(2, 2);
        return true;
    }

public:
    CachedHexLoad(Coefficient& stress) : inner_(stress), stress_(stress) {}
    using LinearFormIntegrator::AssembleRHSElementVect;
    void AssembleRHSElementVect(const FiniteElement& element,
                                ElementTransformation& transformation,
                                Vector& vector) override {
        double hx = 0, hy = 0, hz = 0;
        const IntegrationPoint& corner = Geometries.GetCenter(Geometry::CUBE);
        if (IntRule || !axis_aligned(transformation, hx, hy, hz)) {
            inner_.SetIntRule(IntRule);
            inner_.AssembleRHSElementVect(element, transformation, vector);
            return;
        }
        const double at_center = stress_.Eval(transformation, corner);
        IntegrationPoint origin;
        origin.Set3(0, 0, 0);
        const double at_origin = stress_.Eval(transformation, origin);
        if (at_center != at_origin) {
            inner_.SetIntRule(nullptr);
            inner_.AssembleRHSElementVect(element, transformation, vector);
            return;
        }
        const Key key{transformation.Attribute,
                      std::bit_cast<std::uint64_t>(hx),
                      std::bit_cast<std::uint64_t>(hy),
                      std::bit_cast<std::uint64_t>(hz),
                      std::bit_cast<std::uint64_t>(at_center)};
        const auto found = cache_.find(key);
        if (found == cache_.end()) {
            inner_.SetIntRule(nullptr);
            inner_.AssembleRHSElementVect(element, transformation, vector);
            cache_.emplace(key, vector);
        } else
            vector = found->second;
    }
};
class CachedHexElasticity : public BilinearFormIntegrator {
    ElasticityIntegrator inner_;
    struct Key {
        int attribute;
        std::uint64_t hx, hy, hz;
        bool operator==(const Key& other) const {
            return attribute == other.attribute && hx == other.hx && hy == other.hy &&
                   hz == other.hz;
        }
    };
    struct Hash {
        std::size_t operator()(const Key& key) const {
            std::size_t h = static_cast<std::size_t>(key.attribute);
            for (std::uint64_t part : {key.hx, key.hy, key.hz})
                h ^= part + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }
    };
    std::unordered_map<Key, DenseMatrix, Hash> cache_;

public:
    CachedHexElasticity(Coefficient& lambda, Coefficient& mu) : inner_(lambda, mu) {}
    void AssembleElementMatrix(const FiniteElement& element,
                               ElementTransformation& transformation,
                               DenseMatrix& matrix) override {
        if (IntRule || element.GetGeomType() != Geometry::CUBE) {
            inner_.SetIntRule(IntRule);
            inner_.AssembleElementMatrix(element, transformation, matrix);
            return;
        }
        const IntegrationPoint& center = Geometries.GetCenter(Geometry::CUBE);
        transformation.SetIntPoint(&center);
        const DenseMatrix& jacobian = transformation.Jacobian();
        const double scale = std::max(
            {std::abs(jacobian(0, 0)), std::abs(jacobian(1, 1)), std::abs(jacobian(2, 2)), 1.0});
        const double off = std::abs(jacobian(0, 1)) + std::abs(jacobian(0, 2)) +
                           std::abs(jacobian(1, 0)) + std::abs(jacobian(1, 2)) +
                           std::abs(jacobian(2, 0)) + std::abs(jacobian(2, 1));
        if (!(off <= 1e-12 * scale)) {
            inner_.SetIntRule(nullptr);
            inner_.AssembleElementMatrix(element, transformation, matrix);
            return;
        }
        const Key key{transformation.Attribute,
                      std::bit_cast<std::uint64_t>(jacobian(0, 0)),
                      std::bit_cast<std::uint64_t>(jacobian(1, 1)),
                      std::bit_cast<std::uint64_t>(jacobian(2, 2))};
        const auto found = cache_.find(key);
        if (found == cache_.end()) {
            inner_.SetIntRule(nullptr);
            inner_.AssembleElementMatrix(element, transformation, matrix);
            cache_.emplace(key, matrix);
        } else
            matrix = found->second;
    }
};
class ConductivityCoefficient : public MatrixCoefficient {
    const std::vector<std::array<double, 3>>& values;

public:
    explicit ConductivityCoefficient(const std::vector<std::array<double, 3>>& v)
        : MatrixCoefficient(3), values(v) {}
    void Eval(DenseMatrix& matrix, ElementTransformation& t, const IntegrationPoint&) override {
        matrix.SetSize(3);
        matrix = 0.0;
        for (int i = 0; i < 3; ++i)
            matrix(i, i) = values.at(t.ElementNo)[i];
    }
};
Array<int>
boundary(const mesh::HexMeshArrays& arrays, Mesh& mesh, const std::string& target, int max) {
    Array<int> mark(max);
    mark = 0;
    const std::vector<std::string> faces{
        "face:xmin", "face:xmax", "face:ymin", "face:ymax", "face:zmin", "face:zmax"};
    auto face = std::find(faces.begin(), faces.end(), target);
    bool found = false;
    for (int b = 0; b < mesh.GetNBE(); ++b) {
        int e, info;
        mesh.GetBdrElementAdjacentElement(b, e, info);
        const auto& layer = arrays.attr_table.entries[arrays.attribute[e] - 1].layer;
        if ((face != faces.end() && arrays.bdr_attribute[b] == face - faces.begin() + 1) ||
            target == "layer:" + layer) {
            mark[mesh.GetBdrAttribute(b) - 1] = 1;
            found = true;
        }
    }
    if (!found)
        throw InputError(ErrorCode::INPUT_INVALID, "target has no boundary faces: " + target);
    return mark;
}
void check_floating(const mesh::HexMeshArrays& arrays,
                    FiniteElementSpace& space,
                    const Array<int>& essential) {
    const auto count = arrays.elem_gid.size();
    std::vector<std::size_t> parent(count), sizes(count, 1);
    std::iota(parent.begin(), parent.end(), 0);
    auto root = [&](std::size_t e) {
        while (parent[e] != e) {
            parent[e] = parent[parent[e]];
            e = parent[e];
        }
        return e;
    };
    // Tensor-grid hex indices address the MFEM mesh vertices copied from arrays.vertices;
    // node_gid has one entry per vertex. Q2-only DOFs are added by the FE space below.
    // Connectivity is by vertex identity, including single-node contact.
    // Equal coordinates with distinct vertex indices never join components.
    std::vector<std::size_t> first(arrays.node_gid.size(), count);
    for (std::size_t e = 0; e < count; ++e)
        for (int j = 0; j < 8; ++j) {
            auto& owner = first.at(arrays.hex[8 * e + j]);
            if (owner == count)
                owner = e;
            else {
                auto a = root(e), b = root(owner);
                if (a == b)
                    continue;
                if (sizes[a] < sizes[b])
                    std::swap(a, b);
                parent[b] = a;
                sizes[a] += sizes[b];
            }
        }
    std::vector<bool> constrained(count, false);
    for (std::size_t v = 0; v < first.size(); ++v) {
        if (first[v] == count)
            continue;
        Array<int> dofs;
        space.GetVertexVDofs(static_cast<int>(v), dofs);
        for (int d : dofs)
            if (std::binary_search(essential.begin(), essential.end(), d < 0 ? -1 - d : d))
                constrained[root(first[v])] = true;
    }
    std::map<BodyId, std::string> bodies;
    for (const auto& [name, id] : arrays.attr_table.bodies)
        bodies.emplace(id, name);
    std::vector<std::string> region_names(count), layer_names(count);
    auto minimum = [](std::string& name, const std::string& candidate) {
        if (name.empty() || candidate < name)
            name = candidate;
    };
    for (std::size_t e = 0; e < count; ++e) {
        const auto component = root(e);
        const auto& record = arrays.attr_table.entries.at(arrays.attribute[e] - 1);
        if (!record.region.empty())
            minimum(region_names[component], bodies.at(record.body));
        else
            minimum(layer_names[component], record.layer);
    }
    // Choose by name across all offending components, independent of element order.
    std::string offending;
    for (std::size_t e = 0; e < count; ++e)
        if (root(e) == e && !constrained[e])
            minimum(offending, region_names[e].empty() ? layer_names[e] : region_names[e]);
    if (!offending.empty())
        throw InputError(ErrorCode::INPUT_INVALID, "floating body " + offending);
}
std::string file_bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
} // namespace
int run(const RunInputs& inputs, const std::filesystem::path& output) {
    if (inputs.family == "fem_vem")
        return run_fvm(inputs, output);
    PetscSession petsc;
    int rank = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    std::unique_ptr<io::EventLogWriter> events;
    int prepared = 1;
    if (rank == 0)
        try {
            std::filesystem::create_directories(output);
            events = std::make_unique<io::EventLogWriter>(output / "events.bin");
        } catch (const std::exception&) {
            prepared = 0;
        }
    MPI_Bcast(&prepared, 1, MPI_INT, 0, MPI_COMM_WORLD);
    if (!prepared)
        throw std::runtime_error("cannot create run directory or event log");
    std::uint64_t sequence = 0, window = 0, command = 0;
    auto emit = [&](io::EventPayload payload) {
        if (events)
            events->append({++sequence,
                            std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::system_clock::now().time_since_epoch())
                                .count(),
                            std::move(payload)});
    };
    auto state = [&](io::State::Value value) { emit(io::State{value, window, 0}); };
    auto stop = [&]() {
        int stopped = 0;
        if (rank == 0) {
            auto content = file_bytes(output / "control.jsonl");
            std::size_t begin = 0, end;
            while ((end = content.find('\n', begin)) != std::string::npos) {
                auto line = content.substr(begin, end - begin);
                begin = end + 1;
                try {
                    auto c = Json::parse(line);
                    const auto& seq_value =
                        c.contains("cmd_seq") ? c.at("cmd_seq") : c.at("cmdSeq");
                    if (!seq_value.is_string() && !seq_value.is_integer<std::uint64_t>())
                        throw std::runtime_error("invalid cmd_seq");
                    auto seq = seq_value.as<std::uint64_t>();
                    if (seq == 0 || seq <= command)
                        continue;
                    auto type = c.at("action").as<std::string>();
                    bool applied = type == "STOP" || type == "3";
                    emit(io::ControlAck{seq,
                                        c.contains("client_request_id")
                                            ? c.at("client_request_id").as<std::string>()
                                        : c.contains("clientRequestId")
                                            ? c.at("clientRequestId").as<std::string>()
                                            : "",
                                        static_cast<std::uint8_t>(applied ? 1 : 3),
                                        window,
                                        applied ? "STOP applied" : "unsupported command",
                                        0});
                    command = seq;
                    if (applied) {
                        stopped = 1;
                        break;
                    }
                } catch (const std::exception&) {
                    emit(io::LogLine{2, 0, "invalid control line", "", 0});
                }
            }
        }
        MPI_Bcast(&stopped, 1, MPI_INT, 0, MPI_COMM_WORLD);
        if (stopped)
            emit(io::KernelExit{0, window, "user_stop"});
        return stopped != 0;
    };
    state(io::State::Value::starting);
    try {
        int ranks = 1;
        MPI_Comm_size(MPI_COMM_WORLD, &ranks);
        if (inputs.grid.ranks != ranks)
            throw InputError(ErrorCode::INTERNAL, "grid ranks do not match MPI communicator size");
        // Keep physics selection inside the solver without extending RunInputs.
        // YAML also accepts JSON, matching both case formats validated by the loader.
        const auto case_data = YAML::Load(file_bytes(inputs.case_path));
        const auto physics = case_data["physics"];
        const bool mechanical =
            std::any_of(physics.begin(), physics.end(), [](const YAML::Node& entry) {
                return entry["solver"].as<std::string>() == "fem.solid";
            });
        std::optional<mesh::cut::CutLayerArrays> clipped;
        auto arrays = build_mesh(inputs, &clipped);
        std::vector<std::string> layer_names, material_names(arrays.attr_table.materials.size());
        for (const auto& layer : inputs.stack.layers)
            layer_names.push_back(layer.name);
        for (const auto& [name, id] : arrays.attr_table.materials)
            material_names.at(id - 1) = name;
        io::ResultsWriter writer(
            output, inputs.stack_path, layer_names, material_names, inputs.fields);
        io::ResultsWriter::MeshSummary summary{};
        summary.nx0 = arrays.grid_report.level_axes.front()[0].size() - 1;
        summary.ny0 = arrays.grid_report.level_axes.front()[1].size() - 1;
        // The digest contract uses the finest level index, not the level count.
        summary.L = arrays.grid_report.levels - 1;
        summary.nz = arrays.axes[2].size() - 1;
        const auto nx = arrays.axes[0].size() - 1, ny = arrays.axes[1].size() - 1;
        summary.padded_cells = (nx * ny - (nx - arrays.grid_report.padding[0]) *
                                              (ny - arrays.grid_report.padding[1])) *
                               summary.nz;
        summary.void_cells = arrays.grid_report.void_cells;
        // Each rank has the same global background arrays; hash in canonical GID order.
        std::string raw;
        auto append = [&](std::uint64_t bits) {
            for (int i = 0; i < 8; ++i)
                raw.push_back(static_cast<char>((bits >> (8 * i)) & 255));
        };
        for (auto value : {summary.nx0,
                           summary.ny0,
                           summary.L,
                           summary.nz,
                           static_cast<std::int64_t>(arrays.node_gid.size()),
                           static_cast<std::int64_t>(arrays.elem_gid.size())})
            append(static_cast<std::uint64_t>(value));
        std::vector<std::size_t> nodes(arrays.node_gid.size()), elements(arrays.elem_gid.size());
        std::iota(nodes.begin(), nodes.end(), 0);
        std::iota(elements.begin(), elements.end(), 0);
        std::sort(nodes.begin(), nodes.end(), [&](auto a, auto b) {
            return arrays.node_gid[a] < arrays.node_gid[b];
        });
        std::sort(elements.begin(), elements.end(), [&](auto a, auto b) {
            return arrays.elem_gid[a] < arrays.elem_gid[b];
        });
        for (auto node : nodes)
            for (int c = 0; c < 3; ++c)
                append(std::bit_cast<std::uint64_t>(arrays.vertices[3 * node + c]));
        for (auto element : elements)
            for (int c = 0; c < 8; ++c)
                append(static_cast<std::uint64_t>(arrays.node_gid[arrays.hex[8 * element + c]]));
        summary.mesh_sha256 = mesh::sha256(raw);
        writer.set_mesh(std::move(summary));

        // Demo-scale redundant LU: every rank assembles the same global Q2 problem;
        // output ownership still follows the unsplit Morton column partition.
        Mesh mesh(arrays.vertices.data(),
                  static_cast<int>(arrays.vertices.size() / 3),
                  arrays.hex.data(),
                  Geometry::CUBE,
                  arrays.attribute.data(),
                  static_cast<int>(arrays.attribute.size()),
                  arrays.bdr_quad.data(),
                  Geometry::SQUARE,
                  arrays.bdr_attribute.data(),
                  static_cast<int>(arrays.bdr_attribute.size()),
                  3,
                  3);
        mesh.Finalize(false, false);
        // Distinct physical-face/layer attributes make layer and face targets exact.
        // Include aligned interface attributes (>6) in the stride so they cannot
        // alias an exterior face in another layer.
        const int boundary_stride = mesh.bdr_attributes.Max();
        for (int b = 0; b < mesh.GetNBE(); ++b) {
            int e, info;
            mesh.GetBdrElementAdjacentElement(b, e, info);
            const auto& name = arrays.attr_table.entries[arrays.attribute[e] - 1].layer;
            auto layer = std::find_if(inputs.stack.layers.begin(),
                                      inputs.stack.layers.end(),
                                      [&](const auto& value) { return value.name == name; });
            mesh.GetBdrElement(b)->SetAttribute(
                boundary_stride * static_cast<int>(layer - inputs.stack.layers.begin()) +
                arrays.bdr_attribute[b]);
        }
        mesh.SetAttributes();
        std::unique_ptr<fem::CutRules> cut_rules;
        if (clipped)
            cut_rules = std::make_unique<fem::CutRules>(*clipped, mesh);
        auto bilinear = [&](BilinearFormIntegrator* k) -> BilinearFormIntegrator* {
            return cut_rules ? new fem::CutBilinear(*cut_rules, k) : k;
        };
        auto linear = [&](LinearFormIntegrator* k) -> LinearFormIntegrator* {
            return cut_rules ? new fem::CutLinear(*cut_rules, k) : k;
        };
        H1_FECollection collection(2, 3);
        FiniteElementSpace scalar(&mesh, &collection),
            vector(&mesh, &collection, 3, Ordering::byVDIM);
        GridFunction temperature(&scalar), displacement(&vector);
        temperature = inputs.T_ref;
        displacement = 0.0;
        // Keep each load intact; in particular an alias is one total-power load.
        // Resolve the same concrete targets for every load and mechanical constraint.
        std::map<std::string, std::vector<std::string>> targets;
        auto resolve = [&](const std::string& target) -> const std::vector<std::string>& {
            auto [it, inserted] = targets.try_emplace(target);
            auto& resolved = it->second;
            if (!inserted)
                return resolved;
            if (!target.starts_with("layer:")) {
                resolved.push_back(target);
                return resolved;
            }
            const auto name = target.substr(6);
            auto exists = [&](const std::string& layer_name) {
                return std::any_of(inputs.stack.layers.begin(),
                                   inputs.stack.layers.end(),
                                   [&](const auto& layer) { return layer.name == layer_name; });
            };
            if (exists(name))
                resolved.push_back(target);
            else {
                const auto prefix = name + "#";
                auto count = std::count_if(
                    inputs.stack.layers.begin(), inputs.stack.layers.end(), [&](const auto& layer) {
                        return layer.name.starts_with(prefix);
                    });
                for (decltype(count) k = 0; k < count; ++k) {
                    auto slice = prefix + std::to_string(k);
                    if (!exists(slice))
                        throw InputError(ErrorCode::INPUT_INVALID, "invalid target: " + target);
                    resolved.push_back("layer:" + slice);
                }
            }
            if (resolved.empty())
                throw InputError(ErrorCode::INPUT_INVALID, "invalid target: " + target);
            return resolved;
        };
        auto selects_layer = [](const std::vector<std::string>& resolved,
                                const std::string& layer) {
            return std::find(resolved.begin(), resolved.end(), "layer:" + layer) != resolved.end();
        };
        // Freeze constitutive properties at the reference temperature for this one-way solve.
        const auto& materials = inputs.materials;
        for (const auto& [id, material] : materials) {
            auto warn = [&](bool clamped, const char* property) {
                if (clamped)
                    emit(io::LogLine{2,
                                     0,
                                     "material " + id + "/" + property +
                                         ": T_ref outside table range; clamped to nearest endpoint",
                                     "",
                                     0});
            };
            warn(material.E_clamped, "E");
            warn(material.nu_clamped, "nu");
            warn(material.alpha_clamped, "alpha");
        }
        const std::size_t na = arrays.attr_table.entries.size();
        const auto ne = arrays.elem_gid.size();
        std::vector<Constitutive> mixtures(mechanical ? ne : 0);
        std::vector<std::array<double, 3>> conductivities(ne);
        std::vector<double> fractions(ne, 0);
        struct ElementMaterial {
            const Material* base = nullptr;
            const Material* metal = nullptr;
            std::size_t layer = 0;
        };
        std::vector<ElementMaterial> attribute_materials(na);
        bool conductivity_available = true;
        bool has_copper = false;
        std::vector<double> lambda(na), mu(na), stress(na), source(na, 0);
        std::vector<bool> used(na, false);
        for (auto attribute : arrays.attribute)
            used.at(attribute - 1) = true;
        for (std::size_t a = 0; a < na; ++a) {
            if (!used[a])
                continue;
            const auto& record = arrays.attr_table.entries[a];
            std::string id;
            for (const auto& [name, number] : arrays.attr_table.materials)
                if (number == record.material)
                    id = name;
            auto material = materials.find(id);
            if (material == materials.end())
                throw InputError(ErrorCode::MATERIAL_MAPPING_MISSING,
                                 "material mapping missing: " + id);
            const auto& m = material->second;
            lambda[a] = m.E * m.nu / ((1 + m.nu) * (1 - 2 * m.nu));
            mu[a] = m.E / (2 * (1 + m.nu));
            stress[a] = (3 * lambda[a] + 2 * mu[a]) * m.alpha;
            if (!std::isfinite(lambda[a]) || !std::isfinite(mu[a]) || !std::isfinite(stress[a]))
                throw InputError(ErrorCode::INPUT_INVALID,
                                 "material " + id + ": nonfinite constitutive coefficient");
            auto layer =
                std::find_if(inputs.stack.layers.begin(),
                             inputs.stack.layers.end(),
                             [&](const auto& value) { return value.name == record.layer; });
            if (layer == inputs.stack.layers.end())
                throw InputError(ErrorCode::INPUT_INVALID, "attribute layer is missing");
            auto& lookup = attribute_materials[a];
            lookup.base = &m;
            lookup.layer = static_cast<std::size_t>(layer - inputs.stack.layers.begin());
            if (layer->copper) {
                detail::require_planar_metal_copper(*layer);
                has_copper = true;
                lookup.metal = &materials.at(layer->copper->metal);
            }
        }
        const auto nz = arrays.axes[2].size() - 1;
        const auto columns = nx * ny;
        const auto copper_layers = static_cast<std::size_t>(std::count_if(
            inputs.stack.layers.begin(), inputs.stack.layers.end(), [](const auto& layer) {
                return layer.copper.has_value();
            }));
        if (nz == 0 || columns == 0 ||
            ((!arrays.copper_layer_of_layer.empty() || copper_layers != 0) &&
             arrays.copper_layer_of_layer.size() != inputs.stack.layers.size()) ||
            (!arrays.copper_phi.empty() && arrays.copper_phi.size() != copper_layers * columns))
            throw InputError(ErrorCode::INPUT_INVALID, "invalid copper map dimensions");
        for (double f : arrays.copper_phi)
            if (!std::isfinite(f) || f < 0 || f > 1)
                throw InputError(ErrorCode::INPUT_INVALID, "invalid copper fraction");
        // The replicated serial MFEM mesh retains source element order. ElementNo
        // indexes these tables; only global GIDs determine the Morton column.
        for (std::size_t e = 0; e < ne; ++e) {
            const auto gid = arrays.elem_gid[e];
            const auto& lookup = attribute_materials.at(arrays.attribute[e] - 1);
            const auto& base = *lookup.base;
            const auto* metal = lookup.metal;
            const auto copper = arrays.copper_layer_of_layer.empty()
                                    ? -1
                                    : arrays.copper_layer_of_layer[lookup.layer];
            if (gid < 0 || (metal && static_cast<std::size_t>(gid) / nz >= columns))
                throw InputError(ErrorCode::INPUT_INVALID, "invalid element gid for copper map");
            if ((metal && (copper < 0 || static_cast<std::size_t>(copper) >= copper_layers)) ||
                (!metal && copper != -1))
                throw InputError(ErrorCode::INPUT_INVALID, "invalid copper layer mapping");
            double f = 0;
            if (metal && !arrays.copper_phi.empty())
                f = arrays.copper_phi[static_cast<std::size_t>(copper) * columns +
                                      static_cast<std::size_t>(gid) / nz];
            fractions[e] = f;
            conductivities[e] = {base.k, base.k, base.k};
            // Missing conductivity is legal for mechanical-only legacy cards.
            // Omit that diagnostic for the whole run instead of inventing a value.
            conductivity_available &= base.k > 0 && (!metal || metal->k > 0);
            if (metal && base.k > 0 && metal->k > 0) {
                chipcae::material::copper_laminate_conductivity(
                    base.k, metal->k, f, conductivities[e].data());
            }
            if (mechanical)
                mixtures[e] = mixture(base, metal ? *metal : base, f);
        }
        Array<int> mechanical_essential;
        if (mechanical) {
            if (inputs.fixed.empty()) {
                std::set<int> candidates;
                std::set<int> cut_cells;
                if (clipped)
                    cut_cells.insert(clipped->cut_elem.begin(), clipped->cut_elem.end());
                for (int e = 0; e < mesh.GetNE(); ++e)
                    if (!cut_cells.contains(e)) {
                        Array<int> vertices;
                        mesh.GetElementVertices(e, vertices);
                        for (int v : vertices)
                            candidates.insert(v);
                    }
                // Choose three axis-aligned, non-collinear interior regular-cell
                // vertices on one z plane, matching the constrained components.
                int anchor = -1, along_x = -1, along_y = -1;
                for (int a : candidates) {
                    const double* p = mesh.GetVertex(a);
                    for (int b : candidates) {
                        const double* q = mesh.GetVertex(b);
                        if (q[2] == p[2] && q[1] == p[1] && q[0] > p[0])
                            along_x = b;
                        if (q[2] == p[2] && q[0] == p[0] && q[1] > p[1])
                            along_y = b;
                    }
                    if (along_x >= 0 && along_y >= 0) {
                        anchor = a;
                        break;
                    }
                    along_x = along_y = -1;
                }
                if (anchor < 0)
                    throw InputError(
                        ErrorCode::INPUT_INVALID,
                        "3-2-1 requires three non-collinear vertices of fully interior "
                        "regular cells (six DOFs)");
                for (auto [v, count] :
                     {std::pair{anchor, 3}, std::pair{along_x, 2}, std::pair{along_y, 1}}) {
                    Array<int> dofs;
                    vector.GetVertexVDofs(v, dofs);
                    for (int c = 3 - count; c < 3; ++c)
                        mechanical_essential.Append(dofs[c]);
                }
                mechanical_essential.Sort();
                mechanical_essential.Unique();
                if (mechanical_essential.Size() != 6)
                    throw InputError(ErrorCode::INPUT_INVALID,
                                     "3-2-1 must constrain exactly six DOFs");
                emit(io::LogLine{1, rank, "3-2-1 constrained_dofs=6 (3+2+1)", "", 0});
            } else {
                Array<int> all(mesh.bdr_attributes.Max());
                all = 0;
                for (const auto& requested : inputs.fixed)
                    for (const auto& target : resolve(requested)) {
                        if (target.starts_with("layer:")) {
                            for (int e = 0; e < mesh.GetNE(); ++e)
                                if (arrays.attr_table.entries[arrays.attribute[e] - 1].layer ==
                                    target.substr(6)) {
                                    Array<int> dofs;
                                    vector.GetElementVDofs(e, dofs);
                                    mechanical_essential.Append(dofs);
                                }
                        } else {
                            auto marker = boundary(arrays, mesh, target, all.Size());
                            for (int i = 0; i < all.Size(); ++i)
                                all[i] |= marker[i];
                        }
                    }
                Array<int> boundary_dofs;
                vector.GetEssentialTrueDofs(all, boundary_dofs);
                mechanical_essential.Append(boundary_dofs);
                mechanical_essential.Sort();
                mechanical_essential.Unique();
            }
            check_floating(arrays, vector, mechanical_essential);
        }
        state(io::State::Value::running);
        auto solve = [&](BilinearForm& form,
                         LinearForm& rhs,
                         GridFunction& field,
                         Array<int>& essential,
                         const std::string& name,
                         fem::GhostPenalty* ghost) {
            auto assembly_start = std::chrono::steady_clock::now();
            bool use_gmg = inputs.linear.preconditioner == "column_gmg";
            int np = 1;
            if (use_gmg) {
                MPI_Comm_size(MPI_COMM_WORLD, &np);
                try {
                    prepare_column_gmg(arrays, clipped.has_value(), np, form, essential);
                } catch (const fem::ColumnGmgUnsupported& e) {
                    use_gmg = false;
                    emit(
                        io::LogLine{2,
                                    rank,
                                    std::string("column_gmg not yet available (NOT_IMPLEMENTED: ") +
                                        e.what() + "); falling back to PETSc direct LU",
                                    "",
                                    0});
                }
            }
            form.Assemble();
            if (ghost)
                ghost->AssembleMarkedFaces(form);
            rhs.Assemble();
            form.Finalize(0);
            OperatorPtr op;
            Vector x, b;
            form.FormLinearSystem(essential, field, rhs, op, x, b);
            auto* matrix = op.As<SparseMatrix>();
            if (!matrix)
                throw std::runtime_error("expected serial sparse matrix");
            auto solve_start = std::chrono::steady_clock::now();
            bool solved = false;
            double residual = 0;
            std::uint32_t iterations = 0;
            std::string method = "PETSc.LU";
            if (use_gmg) {
                const auto stats = fem::solve_column_gmg(
                    arrays,
                    clipped.has_value(),
                    np,
                    *form.FESpace(),
                    *matrix,
                    essential,
                    b,
                    x,
                    {.rtol = inputs.linear.rtol, .max_iter = inputs.linear.max_iter});
                residual = stats.relative_residual;
                iterations = stats.iterations;
                method = "PETSc.ColumnGMG";
                solved = true;
                std::ostringstream line;
                line.precision(17);
                line << name << " column_gmg L=" << stats.level_rows.size() - 1
                     << " iterations=" << stats.iterations
                     << " relative_residual=" << stats.relative_residual
                     << " setup_seconds=" << stats.setup_seconds
                     << " solve_seconds=" << stats.solve_seconds;
                emit(io::LogLine{1, rank, line.str(), "", 0});
            }
            if (!solved) {
                Direct direct;
                direct.k1_eligible = !clipped.has_value();
                std::string timing, failure;
                try {
                    residual = direct.solve(*matrix, b, x, inputs.linear, name);
                    iterations = direct.iterations;
                    auto solve_end = std::chrono::steady_clock::now();
                    timing =
                        name + " assembly_seconds=" +
                        std::to_string(
                            std::chrono::duration<double>(solve_start - assembly_start).count()) +
                        " PETSc_CSR_seconds=" + std::to_string(direct.assembly_seconds) +
                        " factor_seconds=" + std::to_string(direct.factor_seconds) +
                        " LU_solve_seconds=" +
                        std::to_string(
                            std::chrono::duration<double>(solve_end - solve_start).count()) +
                        " omega=" + Direct::scientific(direct.refinement.omega) +
                        " eta=" + Direct::scientific(direct.refinement.eta) +
                        " rel=" + Direct::scientific(direct.refinement.rel) +
                        " refine_iterations=" + std::to_string(direct.iterations) +
                        " refine_seconds=" + Direct::scientific(direct.refine_seconds) +
                        direct.timing_suffix();
                } catch (const std::exception& error) {
                    failure = error.what();
                }
                int log_ranks = 1;
                MPI_Comm_size(MPI_COMM_WORLD, &log_ranks);
                auto relay = [&](const std::string& local, int source) {
                    std::string line = rank == source ? local : std::string{};
                    int length = static_cast<int>(line.size());
                    MPI_Bcast(&length, 1, MPI_INT, source, MPI_COMM_WORLD);
                    line.resize(static_cast<std::size_t>(length));
                    MPI_Bcast(line.data(), length, MPI_CHAR, source, MPI_COMM_WORLD);
                    return line;
                };
                // Every direct solve participates, including a rank that threw before timing.
                // Propagate the first failing rank's diagnostic before relaying success logs.
                int failed_rank = failure.empty() ? log_ranks : rank;
                MPI_Allreduce(MPI_IN_PLACE, &failed_rank, 1, MPI_INT, MPI_MIN, MPI_COMM_WORLD);
                if (failed_rank < log_ranks)
                    throw std::runtime_error(relay(failure, failed_rank));
                // Only rank zero owns the writer. Finish all collectives before emitting so
                // a writer failure cannot leave another rank waiting for the next broadcast.
                std::vector<std::string> timings;
                for (int source = 0; source < log_ranks; ++source)
                    timings.push_back(relay(timing, source));
                for (int source = 0; source < log_ranks; ++source)
                    emit(io::LogLine{1, source, timings[static_cast<std::size_t>(source)], "", 0});
            }
            form.RecoverFEMSolution(x, rhs, field);
            ++window;
            emit(io::Residual{method, name, window, iterations, residual, 64, "", 0});
            emit(io::Progress{window, 0, 0, name == "T" ? 0.5 : 1.0, name + " complete"});
        };
        if (inputs.thermal) {
            // Solve for T - T_ref to avoid cancellation between absolute
            // temperatures in thin-domain diffusion/convection systems.
            temperature = 0.0;
            ConductivityCoefficient k(conductivities);
            BilinearForm form(&scalar);
            form.AddDomainIntegrator(bilinear(new DiffusionIntegrator(k)));
            GhostAssembly ghost;
            if (clipped)
                ghost = attach_ghost(form,
                                     scalar.GetVSize(),
                                     arrays,
                                     *clipped,
                                     conductivities,
                                     inputs.ghost_penalty,
                                     1,
                                     fem::ScaleLayout::Element);
            LinearForm rhs(&scalar);
            Array<int> essential, all(mesh.bdr_attributes.Max());
            all = 0;
            std::vector<std::unique_ptr<ConstantCoefficient>> coefficients;
            std::vector<std::unique_ptr<Array<int>>> markers;
            std::vector<std::unique_ptr<CutSurfaceRule>> surface_rules;
            std::set<int> cut_boundary_cells;
            if (clipped)
                cut_boundary_cells.insert(clipped->cut_elem.begin(), clipped->cut_elem.end());
            for (const auto& load : inputs.loads) {
                const auto& resolved = resolve(load.target);
                if (load.type == "heat_source") {
                    double volume = 0;
                    for (int e = 0; e < mesh.GetNE(); ++e)
                        if (selects_layer(resolved,
                                          arrays.attr_table.entries[arrays.attribute[e] - 1].layer))
                            volume += cut_rules ? cut_rules->volumes[e] : mesh.GetElementVolume(e);
                    if (load.total_power && !(volume > 0))
                        throw InputError(ErrorCode::INPUT_INVALID,
                                         "heat_source target has zero volume");
                    const double density = heat_source_density(load, volume);
                    for (std::size_t a = 0; a < na; ++a)
                        if (selects_layer(resolved, arrays.attr_table.entries[a].layer))
                            source[a] += density;
                } else if (load.type == "fixed_temperature" && load.target.starts_with("layer:")) {
                    for (int e = 0; e < mesh.GetNE(); ++e)
                        if (selects_layer(
                                resolved,
                                arrays.attr_table.entries[arrays.attribute[e] - 1].layer)) {
                            Array<int> dofs;
                            scalar.GetElementDofs(e, dofs);
                            for (int d : dofs) {
                                temperature[d] = load.T - inputs.T_ref;
                                essential.Append(d);
                            }
                        }
                } else
                    for (const auto& target : resolved) {
                        if (clipped && load.type == "convection") {
                            surface_rules.push_back(
                                std::make_unique<CutSurfaceRule>(arrays, *clipped, target));
                            form.AddDomainIntegrator(
                                new CutSurfaceMass(*surface_rules.back(), load.h));
                            rhs.AddDomainIntegrator(new CutSurfaceLoad(
                                *surface_rules.back(), load.h * (load.T_inf - inputs.T_ref)));
                            if (target == "boundary:embedded")
                                continue;
                        }
                        if (target == "boundary:embedded")
                            throw InputError(ErrorCode::INPUT_INVALID,
                                             "embedded boundary target requires a cut outline");
                        markers.push_back(std::make_unique<Array<int>>(
                            boundary(arrays, mesh, target, all.Size())));
                        auto& marker = *markers.back();
                        if (load.type == "fixed_temperature") {
                            ConstantCoefficient value(load.T - inputs.T_ref);
                            temperature.ProjectBdrCoefficient(value, marker);
                            for (int i = 0; i < all.Size(); ++i)
                                all[i] |= marker[i];
                        } else if (load.type == "convection") {
                            coefficients.push_back(std::make_unique<ConstantCoefficient>(load.h));
                            form.AddBoundaryIntegrator(new RegularBoundaryMass(*coefficients.back(),
                                                                               mesh,
                                                                               cut_boundary_cells),
                                                       marker);
                            coefficients.push_back(std::make_unique<ConstantCoefficient>(
                                load.h * (load.T_inf - inputs.T_ref)));
                            rhs.AddBoundaryIntegrator(new RegularBoundaryLoad(*coefficients.back(),
                                                                              mesh,
                                                                              cut_boundary_cells),
                                                      marker);
                        }
                    }
            }
            AttributeCoefficient q(source);
            rhs.AddDomainIntegrator(linear(new DomainLFIntegrator(q)));
            Array<int> boundary_dofs;
            scalar.GetEssentialTrueDofs(all, boundary_dofs);
            essential.Append(boundary_dofs);
            essential.Sort();
            essential.Unique();
            solve(form, rhs, temperature, essential, "T", ghost.fast);
            temperature += inputs.T_ref;
            if (stop())
                return 0;
        } else
            for (const auto& load : inputs.loads)
                if (load.type == "uniform_temperature")
                    temperature = load.T;
        if (mechanical) {
            AttributeCoefficient l(lambda), m(mu), s(stress, &temperature, inputs.T_ref);
            std::vector<int> pattern_rows, pattern_columns;
            BilinearForm form(&vector);
            // Repeated hex matrices are reused only past the scalar-LU threshold.
            // Smaller solves keep the original quadrature so their rounded values stay put.
            const bool reuse_hex = !has_copper && vector.GetVSize() > 8000;
            if (has_copper)
                form.AddDomainIntegrator(bilinear(new MixtureElasticity(mixtures)));
            else if (reuse_hex)
                form.AddDomainIntegrator(bilinear(new CachedHexElasticity(l, m)));
            else
                form.AddDomainIntegrator(bilinear(new ElasticityIntegrator(l, m)));
            LinearForm rhs(&vector);
            if (has_copper)
                rhs.AddDomainIntegrator(
                    linear(new MixtureForce(mixtures, temperature, inputs.T_ref)));
            else if (reuse_hex)
                rhs.AddDomainIntegrator(linear(new CachedHexLoad(s)));
            else
                rhs.AddDomainIntegrator(linear(new ThermalForce(s)));
            std::vector<std::array<double, 3>> mechanical_scale(ne);
            for (std::size_t e = 0; e < ne; ++e)
                mechanical_scale[e] = {
                    mixtures[e].C(0, 0), mixtures[e].C(1, 1), mixtures[e].C(2, 2)};
            GhostAssembly ghost;
            if (clipped)
                ghost = attach_ghost(form,
                                     vector.GetVSize(),
                                     arrays,
                                     *clipped,
                                     mechanical_scale,
                                     inputs.ghost_penalty,
                                     3,
                                     fem::ScaleLayout::Element);
            if (ghost.fast) {
                vector_element_pattern(
                    vector, &ghost.fast->marked_faces(), pattern_rows, pattern_columns);
                form.UseSparsity(pattern_rows.data(), pattern_columns.data(), true);
            }
            solve(form, rhs, displacement, mechanical_essential, "U", ghost.fast);
            if (stop())
                return 0;
        }
        // Evaluate summaries on all Q2 nodes, including midside/face/interior nodes.
        GridFunction coordinates(&vector);
        VectorFunctionCoefficient position(3, [](const Vector& x, Vector& v) { v = x; });
        coordinates.ProjectCoefficient(position);
        DenseMatrix normal(3);
        normal = 0.0;
        Vector fit_rhs(3);
        fit_rhs = 0.0;
        int nd = scalar.GetNDofs();
        double tmax = -std::numeric_limits<double>::infinity(), umax = 0;
        std::vector<std::array<double, 3>> top;
        const bool outline_convex =
            !clipped || detail::outline_is_convex(inputs.stack.outline.polygon);
        auto in_domain = [&](double x, double y, double z) {
            if (!clipped)
                return true;
            // outline_contains excludes extension nodes from maxima and PV for nonconvex outlines.
            (void)z;
            return detail::outline_contains(inputs.stack.outline.polygon, outline_convex, x, y);
        };
        auto add_top = [&](double x, double y, double w) {
            top.push_back({x, y, w});
            double phi[3] = {1, x, y};
            for (int a = 0; a < 3; ++a) {
                fit_rhs[a] += phi[a] * w;
                for (int b = 0; b < 3; ++b)
                    normal(a, b) += phi[a] * phi[b];
            }
        };
        for (int i = 0; i < nd; ++i) {
            double x = coordinates[vector.DofToVDof(i, 0)], y = coordinates[vector.DofToVDof(i, 1)],
                   z = coordinates[vector.DofToVDof(i, 2)];
            if (!in_domain(x, y, z))
                continue;
            tmax = std::max(tmax, temperature[i]);
            double mag = 0;
            for (int c = 0; c < 3; ++c)
                mag += std::pow(displacement[vector.DofToVDof(i, c)], 2);
            umax = std::max(umax, std::sqrt(mag));
            if (mechanical && std::abs(z - arrays.axes[2].back()) < 1e-13) {
                double w = displacement[vector.DofToVDof(i, 2)];
                add_top(x, y, w);
            }
        }
        if (mechanical && clipped)
            for (std::size_t s = 0; s < clipped->cut_elem.size(); ++s) {
                int e = clipped->cut_elem[s];
                auto* t = mesh.GetElementTransformation(e);
                for (int q = clipped->sq_off[s]; q < clipped->sq_off[s + 1]; ++q) {
                    if (clipped->sq_side[q] != 5)
                        continue;
                    IntegrationPoint ip;
                    ip.Set3(clipped->sq_xi[0][q], clipped->sq_xi[1][q], clipped->sq_xi[2][q]);
                    Vector x(3), u(3);
                    t->Transform(ip, x);
                    if (std::abs(x[2] - arrays.axes[2].back()) > 1e-13)
                        continue;
                    displacement.GetVectorValue(e, ip, u);
                    add_top(x[0], x[1], u[2]);
                }
            }
        double warpage = 0;
        if (mechanical) {
            double lo = std::numeric_limits<double>::infinity(), hi = -lo;
            if (top.size() < 3)
                throw InputError(ErrorCode::INPUT_INVALID,
                                 "insufficient top-domain samples for plane removal");
            Vector plane(3);
            DenseMatrixInverse inverse(normal);
            inverse.Mult(fit_rhs, plane);
            for (const auto& p : top) {
                double w = p[2] - plane[0] - plane[1] * p[0] - plane[2] * p[1];
                lo = std::min(lo, w);
                hi = std::max(hi, w);
            }
            warpage = hi - lo;
        }
        io::ResultsStep result;
        result.cut_as_hex = inputs.cut_as_hex;
        if (clipped)
            append_cut_output(result, arrays, *clipped, temperature, displacement, rank);
        auto append_diagnostics = [&](io::ResultsPartition& out, std::size_t e) {
            out.copper_fraction.push_back(fractions[e]);
            if (conductivity_available)
                out.conductivity_diag.insert(out.conductivity_diag.end(),
                                             conductivities[e].begin(),
                                             conductivities[e].end());
        };
        if (clipped) {
            std::map<Index, std::size_t> source;
            for (std::size_t e = 0; e < ne; ++e)
                source.emplace(arrays.elem_gid[e], e);
            for (auto* out : {&result.cut, &result.embedded_boundary})
                for (auto gid : out->elem_gid)
                    append_diagnostics(*out, source.at(gid));
        }
        std::set<int> cut_elements;
        if (clipped)
            cut_elements.insert(clipped->cut_elem.begin(), clipped->cut_elem.end());
        auto& part = result.hex;
        std::map<int, Index> local_nodes;
        for (std::size_t e = 0; e < arrays.elem_gid.size(); ++e)
            if (arrays.partitioning[e] == rank &&
                (inputs.cut_as_hex || !cut_elements.contains(e))) {
                for (int j = 0; j < 8; ++j) {
                    int v = arrays.hex[8 * e + j];
                    auto [it, inserted] =
                        local_nodes.emplace(v, static_cast<Index>(local_nodes.size()));
                    part.hex.push_back(it->second);
                    if (inserted) {
                        Array<int> dofs;
                        scalar.GetVertexDofs(v, dofs);
                        int d = dofs[0];
                        const auto* point = mesh.GetVertex(v);
                        part.points.insert(part.points.end(), point, point + 3);
                        part.T.push_back(temperature[d]);
                        for (int c = 0; c < 3; ++c)
                            part.U.push_back(displacement[vector.DofToVDof(d, c)]);
                    }
                }
                append_diagnostics(part, e);
                part.elem_gid.push_back(arrays.elem_gid[e]);
                part.cell_kind.push_back(cut_elements.contains(e) ? 1 : 0);
                auto& record = arrays.attr_table.entries[arrays.attribute[e] - 1];
                part.material_id.push_back(record.material);
                auto it =
                    std::find_if(inputs.stack.layers.begin(),
                                 inputs.stack.layers.end(),
                                 [&](const auto& layer) { return layer.name == record.layer; });
                part.layer_id.push_back(static_cast<int>(it - inputs.stack.layers.begin()) + 1);
            }
        if (detail::q2_export_requested()) {
            const auto stats = detail::write_q2_export(
                output / ("accuracy-q2-rank" + std::to_string(rank) + ".json"),
                mesh,
                scalar,
                displacement,
                temperature,
                arrays.elem_gid,
                arrays.partitioning,
                rank);
            std::ostringstream line;
            line << "q2_export elements=" << stats.elements << " nodes=" << stats.nodes
                 << " bytes=" << stats.bytes << " seconds=" << stats.seconds;
            emit(io::LogLine{1, rank, line.str(), "", 0});
        }
        writer.write_step(0, 0, result);
        // Thermal-only runs retain the zero displacement field. Publish its zero
        // summaries explicitly to satisfy the unchanged ResultsWriter contract.
        const std::string thermal_only = "mechanical physics disabled; zero displacement";
        writer.add_summary(
            "warpage_pv",
            warpage,
            "m",
            0,
            !mechanical ? thermal_only
            : clipped
                ? "Q2 top-domain nodes and mesh cut-top quadrature; least-squares plane removal"
                : "Q2 top nodes; least-squares plane removal");
        writer.add_summary("T_max", tmax, "K", 0);
        writer.add_summary("U_mag_max", umax, "m", 0, mechanical ? "" : thermal_only);
        writer.finalize();
        emit(io::OutputAvailable{window,
                                 0,
                                 "out/step-0.vtkhdf",
                                 rank == 0 ? mesh::sha256(file_bytes(output / "out/step-0.vtkhdf"))
                                           : ""});
        state(io::State::Value::completed);
        emit(io::KernelExit{0, window, "end_reached"});
        return 0;
    } catch (const std::exception& error) {
        emit(io::LogLine{3, rank, error.what(), "", 1});
        state(io::State::Value::failed);
        emit(io::KernelExit{1, window, "error"});
        throw;
    }
}
} // namespace chipcae::solve
