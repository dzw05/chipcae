#pragma once

#include "chipcae/mesh/cut/cut_layer.hpp"
#include "chipcae/mesh/cut/detail/convex_pieces.hpp"

#include <span>

namespace chipcae::mesh::cut::detail {
struct PrismFragmentInput {
    Index fragment_id, parent_elem_gid;
    Local body, material_id, layer_id;
    Ring2 polygon;
    std::vector<Real> z_breaks;
};
struct MergedPrismCell {
    Index aggregate_id;
    std::vector<Index> source_ids, parent_elem_gids;
    Local body, material_id, layer_id;
    Real z0, z1, area, eta;
    std::vector<std::array<Real, 3>> vertices;
    std::vector<std::vector<Local>> faces;
};
struct PrismMergeResult {
    std::vector<MergedPrismCell> cells;
    Index merged_fragments, small_fragments_before, small_fragments_after;
    Real area_before, area_after;
};
// Private production-cut adapter; counts describe collapsed XY footprints.
struct PrismFragmentBatch {
    std::vector<PrismFragmentInput> fragments;
    Real h_f;
    Index cut_fragments, neighbor_fragments;
};
Expected<PrismFragmentBatch> prism_fragments_from_cut(const HexMeshArrays& mesh,
                                                      const CutLayerArrays& cut);
Expected<PrismMergeResult> merge_cut_prisms(const HexMeshArrays& mesh, const CutLayerArrays& cut);
// Internal geometry contract: h_f is the common nominal square-grid spacing;
// eta uses h_f squared, with a strict eta < 0.01 merge gate. Positive-area
// overlap is forbidden within a layer_id, regardless of body/material/z table.
// Endpoints use deterministic, fixed representatives within the default grid
// snap tolerance. Distinct z values across the entire call must be farther apart
// than that tolerance; z tables otherwise match by bits after canonicalizing zero.
// Successful cells are ordered by (layer_id, aggregate_id, z0), with sorted,
// unique source/parent identities repeated over each aggregate's z intervals.
// Counts and areas describe footprints once, independently of interval count.
// Errors are prism/input (invalid or unrepresentable data), prism/no-neighbor
// (a small footprint has no legal compatible union), or prism/topology (final
// invariants). Empty input succeeds with zero statistics when h_f is valid.
Expected<PrismMergeResult> merge_and_extrude_prisms(std::span<const PrismFragmentInput> fragments,
                                                    Real h_f);
} // namespace chipcae::mesh::cut::detail
