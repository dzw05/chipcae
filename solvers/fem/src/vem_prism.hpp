#pragma once

// Private (not installed) solver-side interface for the lowest-order prism
// VEM kernel.  The declarations mirror handoff/rulings/vem-prism-kernel-1.0.md
// section 3 verbatim; this header is not a cross-module contract.

#include "chipcae/schema/stack.hpp"
#include "mfem.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace chipcae::fem::detail {

// R2: bind the mesh-side Expected/Error carrier; chipcae::Expected is a test
// helper only and must never be used by production code.
using chipcae::mesh::Error;
using chipcae::mesh::Expected;

struct PrismMaterial {
    double young, poisson, alpha;
};

struct PrismCellInput {
    std::vector<std::array<double, 2>> vertices; // 2-D footprint, input numbering
    double z0, z1;
    PrismMaterial material;
    double eta, delta_temperature;
    // Passive test-first interface stub: row-major engineering C in
    // (xx,yy,zz,yz,xz,xy) order; alpha3 is active only when C is supplied.
    std::optional<std::array<double, 36>> C{};
    std::array<double, 3> alpha3{};
};

struct PrismElement {
    mfem::DenseMatrix stiffness;         // 6n x 6n
    mfem::DenseMatrix strain_projection; // 6 x 6n, engineering order (xx,yy,zz,xy,yz,xz)
    mfem::DenseMatrix affine_projection; // 6n x 6n
    mfem::Vector thermal_load;           // 6n
    double volume;
};

Expected<PrismElement> prism_element(const PrismCellInput& cell);

struct TraceConstraint {
    int slave_node;
    std::vector<int> master_nodes;
    std::vector<double> weights;
};

Expected<TraceConstraint>
bilinear_trace_constraint(int slave_node, const std::array<int, 4>& corners, double s, double t);

Expected<mfem::SparseMatrix> build_vector_trace_map(int full_node_count,
                                                    std::span<const TraceConstraint> constraints);

struct HybridPrismInput {
    const mfem::Operator& hex27_operator;    // 3N_full x 3N_full, possibly matrix-free
    const mfem::SparseMatrix& hex27_lor;     // Q1 subdivision, full space, regular region only
    const mfem::Vector& hex27_thermal_load;  // 3N_full
    const mfem::SparseMatrix& vem_stiffness; // 3N_full x 3N_full
    const mfem::Vector& vem_thermal_load;    // 3N_full
    const mfem::SparseMatrix& trace;         // P: 3N_full x 3N_master
    std::span<const std::array<double, 3>> master_vertices;
    std::span<const int> essential_dofs;      // master-space, node-major, 0-based
    std::span<const double> essential_values; // metres
};

struct HybridPrismResult {
    mfem::Vector displacement; // 3N_full, with slaves and essential values restored
    int iterations, near_nullspace_rank;
    double true_relative_residual, assembly_seconds, amg_seconds, solve_seconds;
    double true_residual_norm, rhs_norm;
    std::string ksp_type, pc_type;
};

Expected<HybridPrismResult> solve_hybrid_prisms(const HybridPrismInput& input);

struct HybridPrismAuxiliary {
    mfem::SparseMatrix h_master;
    std::optional<mfem::SparseMatrix> k_master;
};

Expected<HybridPrismAuxiliary> assemble_hybrid_auxiliary(const HybridPrismInput& input);

// R8 test hook (private detail).  When probe is non-null the actual GAMG
// preconditioner matrix is copied out, row by row, after KSPSetUp.  The hook is
// read-only: it never changes KSP/PC settings or the solution.
struct HybridPrismProbe {
    std::optional<mfem::SparseMatrix> gamg_pmat;
};

Expected<HybridPrismResult> solve_hybrid_prisms(const HybridPrismInput& input,
                                                HybridPrismProbe* probe);

} // namespace chipcae::fem::detail
