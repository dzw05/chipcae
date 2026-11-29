#pragma once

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
Expected<PrismMergeResult> merge_and_extrude_prisms(std::span<const PrismFragmentInput> fragments,
                                                    Real h_f);
} // namespace chipcae::mesh::cut::detail
