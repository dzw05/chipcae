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
    std::vector<std::size_t> owners; // Parallel to polygons; model.vias input order.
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
enum class ViaFractionPolicy { FullModel, IpcFileExport };
bool rebuild_via_fractions(EcadModel& model,
                           std::string* error,
                           ViaFractionPolicy policy = ViaFractionPolicy::FullModel);
bool apply_material_map_ipc_export(EcadModel& model,
                                   const std::filesystem::path& file,
                                   std::string* error);
// Select a decimal output grid that preserves every continuous drill center.
double via_ring_dbu(const EcadModel& model);
// Templates retain their 0.1um shape grid; translation uses the requested output grid.
// Pure function: pending vias are ignored.
std::vector<ViaRingLayer> build_via_rings(const EcadModel& model, double output_dbu = 1e-7);
} // namespace chipcae::geometry::ecad::detail
