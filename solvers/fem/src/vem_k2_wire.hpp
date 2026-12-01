#pragma once

#include "vem_prism_k2.hpp"

namespace chipcae::fem::detail {
struct Hex27K2Patch {
    // Caller-assembled Q2 operator; no solver or preconditioner is selected.
    // Node-major vector order 3*i+c. Face order is tensor i+3*j.
    std::vector<K2Point> nodes;
    std::vector<std::array<std::size_t, 9>> faces;
    K2Matrix stiffness;
    std::vector<double> load;
};
struct PrismK2WireCell {
    PrismK2Input geometry;
    std::vector<double> full_load; // Required, including three cell-mean loads.
};
struct SharedQ2K2Face {
    std::size_t prism_cell, prism_face, hex_face;
};
struct K2TraceConstraint {
    std::size_t slave;
    std::vector<std::size_t> masters;
    std::vector<double> weights;
};
struct PrismK2WireAssembly {
    std::vector<PrismK2Element> elements;
    std::vector<std::vector<std::size_t>> cell_boundary_nodes;
    std::vector<std::size_t> independent_nodes;
    std::vector<K2TraceConstraint> constraints; // Ascending slave, sorted masters.
    K2Matrix scalar_trace;                      // Full boundary values = T * independent values.
    K2Matrix stiffness; // T_vec^T * (Khex + assembled Schur blocks) * T_vec.
    std::vector<double> load;
};
// Conforming prism boundary entities are shared by exact geometric keys (zero
// signs normalized). Hex interfaces must be explicitly listed. No snapping,
// inferred material, hanging-face clipping, global solver, or AMG default.
// Q2 trace semantics follow vem_prism_k2.hpp; the mean row is an integral,
// never a center-node value. Geometry establishes all eight orientations.
Expected<PrismK2WireAssembly> assemble_prism_k2_patch(std::span<const PrismK2WireCell> prisms,
                                                      const Hex27K2Patch& hex,
                                                      std::span<const SharedQ2K2Face> shared_faces);
} // namespace chipcae::fem::detail
