#pragma once

#include "chipcae/mesh/background/trace_mapping.hpp"

#include <iosfwd>

namespace chipcae::mesh::trace {
// Diagnostic identities retain input order, including repeated IDs. Missing metadata
// stays empty; it must not be inferred from spatial proximity.
struct HoleIdentity {
    std::string id, net, padstack, first, last;
    // An independent source diagnostic may supply this value. The mapper never
    // substitutes polygon area or its own consumed volume for a missing analytic value.
    std::optional<Real> analytic_union_m3;
    std::string unverified_reason{}; // Empty only when an independent volume is available.
};
struct RingOwnership {
    std::string layer; // Polyset layer name, not stack index.
    std::size_t ring = 0, hole = 0;
};
struct SourceOwnership {
    PolysetLayer shape; // Original pre-union source; same DBU as the formal polyset.
    std::size_t hole = 0;
};
struct AttributionInput {
    std::vector<HoleIdentity> holes;
    std::vector<RingOwnership> rings;
    std::vector<SourceOwnership> sources;
};
struct HoleConsumption {
    // Native (i*ny+j)*nz+k indices, ascending; each cell occurs once.
    std::map<std::size_t, Real> cells_m3;
    Real consumed_m3 = 0, shared_m3 = 0;
};
struct AttributedMapping {
    Mapping mapping;
    std::vector<HoleConsumption> holes; // Same cardinality/order as input identities.
    std::size_t repeated_ids = 0, repeated_ring_owners = 0;
    std::size_t one_to_many = 0, duplicated_holes = 0, unassigned_holes = 0;
    Real shared_m3 = 0, unowned_m3 = 0;
    // With pre-union sources, ownership is integrated in an observation pass whose
    // observer rings add sweep events. The formal mapping always comes from the plain
    // pass; the observation pass must match it per cell and per layer within the
    // mapping gate (relative copper volume <= 1e-12, zero copper exactly zero) or the
    // attribution fails. Counts stay zero when no observation pass was needed.
    std::size_t observer_cells_checked = 0, observer_layers_checked = 0;
    Real observer_max_relative = 0;
};
// Observe the existing clipping sweep. Owner volumes intersect actual occupied
// copper; shared copper is reported, never silently divided between identities.
// Repeated identical ring/owner records are counted once geometrically. Unknown
// layers, rings or owner indices fail through the ordinary trace_mapping error.
[[nodiscard]] Expected<AttributedMapping>
map_traces_attributed(const StackModel& stack,
                      const Polyset& polyset,
                      const std::vector<Column>& columns,
                      const std::map<std::string, Real>& conductivity,
                      const Grid& grid,
                      Kind kind,
                      std::string_view raw_layout,
                      const AttributionInput& attribution);
// CSV carries every identity, even duplicates and unassigned holes. No tolerance
// or acceptance verdict is inferred; absent analytic values are UNVERIFIED.
[[nodiscard]] Expected<bool> write_attribution_csv(std::ostream& output,
                                                   const AttributionInput& input,
                                                   const AttributedMapping& result);
} // namespace chipcae::mesh::trace
