#pragma once

#include "chipcae/mesh/background/trace_attribution.hpp"
#include "chipcae/schema/stack.hpp"

#include <jsoncons/json.hpp>

namespace chipcae::mesh::screen_real_trace {
using Json = jsoncons::json;

struct FileRef {
    std::filesystem::path path;
    std::string logical_name, sha256;
    std::uint64_t length;
};

struct LayerV1 {
    std::string id, material;
    double thickness_um, copper_thickness_um;
};

struct DrillV1 {
    std::array<double, 2> center_um;
    double diameter_um, wall_um;
};

struct ConnectionV1 {
    std::string id, feature, first, last, metal;
    // Only the ECAD importer owns drilled rings. Supplemental polygons are
    // separate union operands, even when they overlap planar artwork.
    using Rings = std::vector<std::vector<std::array<double, 2>>>;
    std::variant<DrillV1, Rings> section;
};

struct ManifestV1 {
    Json inventory; // Validated source records, without the grid
    std::string manifest_sha256, format, representation;
    std::string stack_name, polyset_name;
    std::vector<LayerV1> layers;
    std::vector<ConnectionV1> connections;
    std::map<std::string, double> conductivity;
    std::array<std::vector<double>, 3> axes_m;
    std::size_t cells = 0;
    std::vector<std::string> missing;
    std::uint64_t input_bytes = 0;
    std::string raw_layout, material_map;
};

struct PreparedInputV1 {
    StackModel stack;
    Polyset polyset;
    std::vector<std::string> warnings;
    trace::AttributionInput attribution{};
};

struct ProjectionV1 {
    bool native_order = false;
    Json mapper;
    std::string attribution_csv;
    Json attribution_counts;
    std::vector<std::string> risks;
    std::vector<std::array<double, 3>> materials;
    std::vector<double> layer_volume_m3;
    // I25 C order [ny,nx,nz], k fastest. Material IDs index materials.
    std::vector<std::uint32_t> material;
    std::vector<double> fraction, vertical_fraction;
    std::vector<std::uint8_t> through, direction, unconfirmed;
};

struct RunEvidenceV1 {
    double load_s = 0, import_s = 0, mapping_s = 0, write_s = 0;
    std::uint64_t exchange_bytes = 0;
};

// File names, layer and connection IDs are unique, case sensitive, and kept
// in input order. Only the material table is sorted by UTF-8 ID. A nonempty
// missing list requires an evidence-only run with exit 77.
[[nodiscard]] Expected<ManifestV1> load_manifest(const std::filesystem::path& path);
[[nodiscard]] Expected<PreparedInputV1> prepare_inputs(const ManifestV1& manifest,
                                                       const std::filesystem::path& staging);
[[nodiscard]] Expected<ProjectionV1> map_projection(const ManifestV1& manifest,
                                                    const PreparedInputV1& inputs);
[[nodiscard]] Expected<ProjectionV1> map_native_projection(const ManifestV1& manifest,
                                                           const PreparedInputV1& inputs);
[[nodiscard]] Expected<bool> write_evidence(const std::filesystem::path& staging,
                                            const std::filesystem::path& output,
                                            const ManifestV1& manifest,
                                            const ProjectionV1* projection,
                                            RunEvidenceV1& cost);
} // namespace chipcae::mesh::screen_real_trace
