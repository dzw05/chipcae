#pragma once

#include <array>
#include <chipcae/geometry/ecad/ipc2581.hpp>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace chipcae::geometry::ecad::screen_layers {
// Leaf-owned v1 interface; no existing I1/I25 type is extended.
struct InputRefV1 {
    std::filesystem::path file;
    std::string sha256;
};
struct LayerSourceV1 {
    std::string name;
    int number = 0;
    std::string location;
    InputRefV1 input;
    std::optional<std::vector<Polygon>> openings;
};
struct EvidenceRecordV1 {
    std::string version, source, sha256;
    std::vector<std::string> depends_on;
    bool operator==(const EvidenceRecordV1&) const = default;
};
struct EvidenceV1 {
    std::vector<std::pair<std::string, std::optional<EvidenceRecordV1>>> records;
    std::string applicability;
    std::optional<std::vector<std::string>> risks;
    bool operator==(const EvidenceV1&) const = default;
};
struct MaterialV1 {
    std::string id, kind = "scalar";
    std::array<double, 3> conductivity{12, 12, 12};
};
struct BlockV1 {
    std::variant<std::int64_t, std::string> id = std::int64_t{17};
    std::string layer, material;
    std::array<std::int64_t, 4> rect_um{};
    bool operator==(const BlockV1&) const = default;
};
struct DieV1 {
    std::string id, layer, material;
    std::array<std::int64_t, 4> rect_um{};
    double power_W = 0;
    std::vector<std::array<std::int64_t, 4>> spots;
    bool operator==(const DieV1&) const = default;
};
struct AdaptContextV1 {
    InputRefV1 material_map;
    std::vector<std::string> physical_order, expected_layers;
    std::vector<LayerSourceV1> sources;
    std::vector<MaterialV1> materials;
    std::optional<EvidenceV1> material_evidence;
    std::vector<BlockV1> material_blocks;
    std::vector<DieV1> dies;
    std::vector<std::int64_t> x_um, y_um, refinement;
    std::string method = "cc_struct_tpfa/1";
    std::vector<std::string> known_violations;
};
struct LayerV1 {
    std::string source, material, metal;
    double thickness_m = 0;
};
struct PartitionV1 {
    std::int64_t block_id = 0, source_id = 0;
    std::array<std::int64_t, 6> bounds{};
    std::string layer, material;
    std::optional<std::string> die_id;
    bool operator==(const PartitionV1&) const = default;
};
struct CoverageV1 {
    std::string layer;
    std::int64_t copper_area_dbu2 = 0;
    double copper_volume_m3 = 0;
    std::vector<std::array<std::int64_t, 4>> copper_rectangles_dbu;
};
struct RequirementV1 {
    std::string method, item, status, source, missing, responsible_role;
};
struct ProjectionV1 {
    // Sealed producer associations and SI axes retained for independent replay.
    InputRefV1 material_map;
    std::vector<LayerSourceV1> sources;
    std::vector<MaterialV1> materials;
    std::vector<std::string> expected_layers;
    std::vector<double> x_m, y_m;
    std::vector<std::int64_t> refinement;
    double dbu_m = 0;
    std::vector<LayerV1> layers;
    std::vector<double> z_m;
    std::vector<BlockV1> material_blocks;
    std::vector<DieV1> dies;
    EvidenceV1 material_evidence;
    std::vector<PartitionV1> partitions;
    std::vector<CoverageV1> coverage;
    std::vector<Via> vias;
    std::vector<RequirementV1> requirements;
    std::string numerical_status;
    bool eligible = false;
};
struct DiagnosticV1 {
    std::string code, source, field, reason;
};
struct AdaptResultV1 {
    std::optional<ProjectionV1> projection;
    std::vector<DiagnosticV1> diagnostics;
};
AdaptResultV1 adapt_v1(const EcadModel&, const AdaptContextV1&);
std::string serialize_v1(const ProjectionV1&);
AdaptResultV1 deserialize_v1(const std::string&);
} // namespace chipcae::geometry::ecad::screen_layers
