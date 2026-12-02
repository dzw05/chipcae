#pragma once

#include "chipcae/geometry/ecad/ipc2581.hpp"

#include <map>
#include <set>

namespace Clipper2Lib {
template <typename T>
struct Point;
}

namespace chipcae::geometry::ecad::detail {
std::vector<Polygon>
polygons_from_paths(const std::vector<std::vector<Clipper2Lib::Point<std::int64_t>>>& paths);

// Import-local geometry uses the fine sidecar grid. The public model retains its DBU.
struct SoldermaskOpeningLayer {
    std::vector<Polygon> openings;
    std::set<std::uint64_t> opening_lines;
    bool enabled = false;
    std::string fill_material;
};
struct SoldermaskOpeningContext {
    double dbu_m = 1e-7;
    std::map<std::string, SoldermaskOpeningLayer> layers;
    // Element + line cannot distinguish diagnostics for references sharing a line.
    std::set<std::uint64_t> preserved_spr_lines;
};
inline std::filesystem::path opening_polyset_path(const std::filesystem::path& polyset) {
    return polyset.parent_path() /
           (polyset.stem().string() + ".openings" + polyset.extension().string());
}
inline const SoldermaskOpeningLayer* enabled_opening(const SoldermaskOpeningContext* context,
                                                     const std::string& name) {
    if (!context)
        return nullptr;
    const auto found = context->layers.find(name);
    return found != context->layers.end() && found->second.enabled ? &found->second : nullptr;
}
ImportResult read_ipc2581_openings(const std::filesystem::path& file,
                                   SoldermaskOpeningContext& context);
bool restore_solder_masks_openings(EcadModel& model,
                                   const std::filesystem::path& material_map,
                                   SoldermaskOpeningContext& context,
                                   std::string* error = nullptr);
bool validate_mapped_targets_openings(const EcadModel& model,
                                      const SoldermaskOpeningContext& context,
                                      std::string* error = nullptr);
bool to_stack_openings(const EcadModel& model,
                       const SoldermaskOpeningContext& context,
                       const std::filesystem::path& json_file,
                       const std::filesystem::path& polyset_file,
                       std::string* error = nullptr);
} // namespace chipcae::geometry::ecad::detail
