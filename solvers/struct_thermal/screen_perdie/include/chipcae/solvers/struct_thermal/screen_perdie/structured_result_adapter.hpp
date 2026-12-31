#pragma once

#include "perdie_v1.hpp"

namespace chipcae::solvers::struct_thermal::screen_perdie::v1 {

// These identities must come from the original mesh/material mapping, not
// from temperatures, inferred die membership, or a legacy result display.
struct StructuredCellBindingV1 {
    Id native_region_id, elem_gid;
};
struct StructuredRegionDescriptorV1 {
    Id id;
    std::optional<std::string> die;
    std::string layer, material, side;
    XYZ lo_m, hi_m;
};

// Actual struct_thermal::Problem axes and ambient, Result.rise/reference_K/
// source_W, and the explicitly bound original mesh and source metadata.
// Every cell column is in solver ijk order, p=(i*ny+j)*nz+k. Nominal sources
// include zero-power dies; actual injected power is not reconstructed.
// The view is borrowed for a synchronous call; no solver or publication call.
struct StructuredResultViewV1 {
    std::span<const double> x_m, y_m, z_m;
    std::span<const double> rise, source_W;
    std::optional<double> reference_K;
    double ambient_K;
    std::span<const StructuredCellBindingV1> cells;
    std::span<const StructuredRegionDescriptorV1> regions;
    std::span<const Source> sources;
};

// Build exact structured support geometry and delegate the permutation,
// provenance/geometry validation and rise-to-absolute conversion to normalize.
[[nodiscard]] Normalized normalize_structured_result(StructuredResultViewV1);

} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1
