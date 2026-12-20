// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace screen_mapping_gate {
enum class Status { pass, fail, unverified };
struct Point {
    std::int64_t x{}, y{};
};
struct Polygon {
    std::string id, layer;
    std::vector<Point> outer;
    std::vector<std::vector<Point>> holes;
};
struct Material {
    std::string id;
    double conductivity{};
};
struct Layer {
    std::string id;
    std::int64_t bottom{}, top{};
};
struct Via {
    std::string id, first_layer, last_layer;
    Point center;
    std::int64_t inner_radius{}, outer_radius{};
};
struct LayoutV1 {
    std::string schema{"mapping-layout/1"};
    double metres_per_dbu{1};
    std::array<std::size_t, 3> dimensions{1, 1, 1};
    std::vector<std::int64_t> x{0, 4}, y{0, 4}, z{0, 1};
    std::vector<Layer> layers{{"L0", 0, 1}};
    std::vector<Material> materials{{"dielectric", 1}, {"copper", 4}};
    std::vector<Polygon> copper;
    std::vector<Via> vias;
    bool original_layout{true}, connectivity_evidence{true}, required_geometry{true};
    double source_power{};
};
struct CellObservation {
    double copper_volume{};
    std::array<double, 2> fractions{1, 0}; // dielectric, copper
    std::array<double, 3> conductivity{1, 1, 1};
};
struct Connection {
    std::string id, via_id, first_layer, last_layer;
    double contribution{}; // copper cross-section in m^2
};
struct Bridge {
    std::string id, layer, axis;
    bool spanning{};
};
struct MappingObservationV1 {
    std::string schema{"mapping-observation/1"}, tensor_kind{"diag3"};
    std::vector<CellObservation> cells;
    std::vector<double> layer_copper_volumes;
    std::vector<Connection> connections;
    std::vector<Bridge> bridges;
    std::vector<std::string> evidence_refs;
    bool vendor_equivalent{};
};
struct Check {
    std::string check_id, object_id;
    Status status{Status::unverified};
    double value{};
    std::string unit, reason;
};
struct Report {
    std::vector<Check> checks;
};
// Internal proposed API only. Tests supply independently derived expectations.
Report check_mapping(const LayoutV1&, const MappingObservationV1&);
Status check_relative_error(double signed_relative_error);
std::size_t cell_index(
    std::size_t i, std::size_t j, std::size_t k, std::size_t nx, std::size_t ny, std::size_t nz);
std::string serialize_report(const Report&);
Report deserialize_report(const std::string&);
} // namespace screen_mapping_gate
