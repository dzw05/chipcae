#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace chipcae::geometry::ecad {
struct Polygon {
    std::vector<std::array<std::int64_t, 2>> points;
};
struct EcadLayer {
    std::string name;
    std::string material;
    std::string function;
    double thickness_m = 0;
    bool copper = false;
    std::vector<Polygon> polygons;
    std::string metal{}; // Mapped copper metal ID; material stores the base dielectric ID.
};
// First occurrence of a mask name, in source stack order. Position counts retained layers.
struct OmittedMask {
    EcadLayer layer;
    std::size_t position = 0;
};
struct UnsupportedElement {
    std::string code = "IMPORT_UNSUPPORTED_ELEMENT";
    std::string element;
    std::uint64_t line = 0;
    std::string context{};
};
struct ImportReport {
    std::vector<UnsupportedElement> unsupported;
    // Successful geometry checks; callers choose where to render this evidence.
    std::vector<UnsupportedElement> geometry_checks;
};
// Circular drill diameter is the outer conductor diameter. A referenced material
// Spec/General/Property named PLATING_THICKNESS supplies radial thickness (with unit).
// Thickness >= radius denotes solid fill; absent thickness is reported unsupported.
struct Via {
    std::string id, padstack, start_layer, end_layer;
    // Continuous drill center in DBU; polygon vertices remain integer coordinates.
    std::array<double, 2> position{};
    double outer_radius_dbu = 0, inner_radius_dbu = 0;
    std::vector<std::size_t> dielectric_layers;
    std::string plating_source{};
    std::string plating_reference{};
    std::size_t parse_index = 0;
    // Preserve the selected binary64 input; radius subtraction loses source precision.
    double plating_thickness_m = 0;
    // Distance between the two end-arc centers. For slots the radii above are end-arc
    // radii. Round holes have zero straight length and ignore the angle.
    double slot_length_dbu = 0;
    double slot_angle_rad = 0; // Major axis, counter-clockwise from +x.
    std::string net{};
    std::uint64_t source_line = 0;
};
struct PendingVia {
    std::string id, start_layer, end_layer;
    // Continuous drill center in DBU; polygon vertices remain integer coordinates.
    std::array<double, 2> position{};
    double diameter_dbu = 0; // Twice the outer end-arc radius for slots.
    std::size_t parse_index = 0;
    double slot_length_dbu = 0;
    double slot_angle_rad = 0;
    std::string padstack{}, net{};
    std::uint64_t source_line = 0;
};
struct ComponentPad {
    std::string id;
    std::array<std::int64_t, 2> position{};
};
struct Component {
    std::string id, package;
    std::array<std::int64_t, 2> position{};
    double rotation_degrees = 0;
    bool mirror = false;
    Polygon outline;
    std::vector<ComponentPad> pads;
    // Opposite-side package view, already mirrored in the package definition.
    // Both outlines use board coordinates after the component placement transform.
    Polygon other_side_outline;
    double other_side_outline_width_m = 0;
};
struct ViaFraction {
    std::size_t layer = 0;
    // Cell bounds in dbu; fraction is unioned conductor area / rectangular cell area.
    std::array<double, 2> lower{}, upper{};
    double fraction = 0;
    std::size_t via_count = 0;
};
struct PadCopperSource {
    std::string padstack, net, layer;
    std::array<double, 2> position{};
    Polygon polygon;
    std::uint64_t line = 0;
    double circle_radius_m = 0; // Zero means an unsupported analytic source shape.
};
struct EcadModel {
    std::string id = "ipc2581";
    double dbu_m = 1e-6;
    std::vector<EcadLayer> layers;
    Polygon outline;
    ImportReport report;
    std::vector<Via> vias;
    std::vector<PadCopperSource> pad_copper_sources;
    std::vector<Component> components;
    // Import initializes one bounding cell per crossed dielectric layer.
    std::vector<ViaFraction> via_fractions;
    std::vector<OmittedMask> omitted_masks;
    std::vector<PendingVia> vias_missing_plating;
};
struct ImportResult {
    EcadModel model;
    std::string error;
    explicit operator bool() const noexcept { return error.empty(); }
};

// Loads a JSON object mapping ECAD material names to material library IDs and
// applies it to every layer. Missing entries are reported as MATERIAL_MAPPING_MISSING.
bool apply_material_map(EcadModel& model,
                        const std::filesystem::path& file,
                        std::string* error = nullptr);

// Restore masks with finite positive source thickness and a matching material-map key.
// Captures stay unchanged; repeated calls preserve existing layers and add no duplicates.
bool restore_solder_masks(EcadModel& model,
                          const std::filesystem::path& material_map,
                          std::string* error = nullptr);

bool validate_mapped_targets(const EcadModel& model, std::string* error = nullptr);

// Parses IPC-2581 with Expat's streaming interface; XML content is never retained as a tree.
ImportResult read_ipc2581(const std::filesystem::path& file);
// Recompute via fractions on caller-supplied rectangular cells (dbu).
// Copper layers are rejected. Overlapping conductors are unioned, including annular holes.
bool rasterize_vias(const EcadModel& model, std::vector<ViaFraction>& cells);
// Emits stack/0.2 JSON and its binary polyset sidecar.
// Copper layers require mapped base and metal IDs; call apply_material_map first.
bool to_stack(const EcadModel& model,
              const std::filesystem::path& json_file,
              const std::filesystem::path& polyset_file,
              std::string* error = nullptr);
} // namespace chipcae::geometry::ecad
