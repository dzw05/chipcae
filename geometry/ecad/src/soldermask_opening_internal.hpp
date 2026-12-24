#pragma once

#include "chipcae/geometry/ecad/ipc2581.hpp"

#include <map>
#include <set>

namespace Clipper2Lib {
template <typename T>
struct Point;
}

namespace chipcae::geometry {
struct Defect;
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
    struct PinCopper {
        std::string component, pin, net, layer;
        // Copper geometry on the model DBU, bound only after a unique mask pair proof.
        std::vector<Polygon> polygons;
    };
    std::vector<PinCopper> pin_copper;
    double dbu_m = 1e-7;
    std::map<std::string, SoldermaskOpeningLayer> layers;
    struct Reference {
        // Empty for references that cannot be modeled as mask openings.
        std::string layer;
        bool consumed = false;
    };
    // Source order after existing copper/metadata resolution, before mask consumption.
    std::map<std::uint64_t, std::vector<Reference>> spr_references;
    // Compacted classifier ID -> original source occurrence ID for surviving SPRs.
    std::map<std::string, std::string> spr_defect_ids;
};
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
void restore_soldermask_opening_defect_ids(std::vector<Defect>& defects,
                                           const SoldermaskOpeningContext& context);
bool validate_mapped_targets_openings(const EcadModel& model,
                                      const SoldermaskOpeningContext& context,
                                      std::string* error = nullptr);
bool to_stack_openings(const EcadModel& model,
                       const SoldermaskOpeningContext& context,
                       const std::filesystem::path& json_file,
                       const std::filesystem::path& polyset_file,
                       std::string* error = nullptr);
} // namespace chipcae::geometry::ecad::detail
