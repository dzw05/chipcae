#pragma once

#include "chipcae/schema/stack.hpp"

#include <cstdint>
#include <string_view>

namespace chipcae::mesh::trace {
enum class Kind { scalar, diag3, inplane2_kz };
enum class Feature { via, tsv, ball, bump };

// Constant polygon section in polyset DBUs, including both named layers.
// Use multiple disjoint layer ranges for changing sections. Imported via rings
// already in the polyset need no additional column.
struct Column {
    Feature feature;
    std::string first, last, metal;
    PolysetLayer section;
};
struct Grid {
    std::vector<Real> x, y, z;
}; // metres, stack starts at z=0
struct Projection {
    Grid grid;
    // cc_struct_tpfa/1: z fastest, (i*ny+j)*nz+k. Zero-based material IDs.
    std::vector<std::uint32_t> material;
    std::vector<Real> fraction, vertical_fraction; // metal volume and common z area fractions
    std::vector<std::uint8_t> through;             // proven straight channels (x=1,y=2,z=4)
    std::vector<std::uint8_t> direction;           // nonzero: 方向性未表达、需局部精算或升级
    std::vector<std::uint8_t> unconfirmed;         // residual metal may have tortuous paths
};
struct Mapping {
    std::string raw_sha256;
    Kind kind;
    // Exact duplicates share the first encountered index. Scalar repeats k three times.
    std::vector<std::array<Real, 3>> materials;
    Projection projection;
    std::vector<Real> layer_volume; // in-domain metal m^3, stack order
    std::size_t direction_count = 0;
    [[nodiscard]] std::string_view direction_warning() const noexcept {
        return direction_count ? "方向性未表达、需局部精算或升级" : "";
    }
    std::string layout_signature, material_signature, projection_signature, signature;
};
// Requires ECAD. Consume the mapped ECAD stack and its polyset. Names in each
// table must be unique. Missing references and unlocated fractions fail closed.
// Within a polygon set use NonZero fill. Separate features combine by union.
// raw_layout contains original source bytes (a deterministic bundle for directories).
[[nodiscard]] Expected<Mapping> map_traces(const StackModel& stack,
                                           const Polyset& polyset,
                                           const std::vector<Column>& columns,
                                           const std::map<std::string, Real>& conductivity,
                                           const Grid& grid,
                                           Kind kind,
                                           std::string_view raw_layout);
} // namespace chipcae::mesh::trace
