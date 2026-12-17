#pragma once

#include "chipcae/geometry/ecad/ipc2581.hpp"

#include <optional>
#include <vector>

namespace chipcae::geometry::ecad::detail {
struct ViaRingDeviation {
    double radius_m = 0;
    int n = 0;
    double max_deviation_m = 0;
};
struct ViaRingLayer {
    std::vector<Polygon> polygons;
    std::string metal;
    bool mixed_metal = false;
    bool file_source = false, map_source = false;
    std::size_t count = 0;
    std::optional<double> thickness_m;
    std::vector<std::string> references;
    std::vector<ViaRingDeviation> deviations;
};
// Syntax-only validation for staging material overrides before a model is mapped.
bool validate_material_map_file(const std::filesystem::path& file, std::string* error);
void normalize_via_ring(Polygon& polygon, bool hole);
// Recompute the reader's bounding cells after file or map plating is resolved.
bool rebuild_via_fractions(EcadModel& model, std::string* error);
// TEST-FIRST stubs: preserve baseline behavior until the export policy is implemented.
enum class ViaFractionPolicy { FullModel, IpcFileExport };
inline bool
rebuild_via_fractions(EcadModel& model, std::string* error, ViaFractionPolicy /* policy */) {
    return rebuild_via_fractions(model, error);
}
inline bool apply_material_map_ipc_export(EcadModel& model,
                                          const std::filesystem::path& file,
                                          std::string* error) {
    return apply_material_map(model, file, error);
}
// All coordinates use the file-wide 0.1um DBU. Pure function: pending vias are ignored.
std::vector<ViaRingLayer> build_via_rings(const EcadModel& model);
} // namespace chipcae::geometry::ecad::detail
