#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace chipcae::screen_compare::v2 {
// Candidate SI representation; no conversion to the v1 solver plan.
struct Material {
    std::string id;
    double conductivity;
};
struct Layer {
    std::string id, material_id;
    double zmin, zmax;
};
struct Boundary {
    enum class Kind { adiabatic, temperature, convection };
    Kind kind;
    double temperature_K = 0;
    double h_W_m2K = 0;
};
struct SurfaceSource {
    std::string id;
    std::array<double, 4> rect;
    double z, power_W;
};
struct Case {
    std::array<double, 4> footprint;
    std::vector<double> z;
    std::vector<Material> materials;
    std::vector<Layer> layers;
    // Stable order: xmin, xmax, ymin, ymax, zmin, zmax.
    std::array<Boundary, 6> boundaries;
    std::vector<SurfaceSource> surface_sources;
};
// Throws invalid_argument with a reason on invalid candidate input. IDs are
// unique per collection, references must exist, and input array order is retained.
Case parse(std::string_view raw);
} // namespace chipcae::screen_compare::v2
