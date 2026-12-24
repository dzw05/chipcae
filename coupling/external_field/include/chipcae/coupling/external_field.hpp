#pragma once
#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>
namespace chipcae::coupling::external_field {
struct TargetPoint {
    std::size_t target_id, cell_id;
    std::array<double, 3> coordinates_m;
};
struct Binding {
    std::size_t target_id, source_cv_id;
    double weight;
};
struct Request {
    std::filesystem::path thermal_json, temperature_csv, target_mesh;
    std::string thermal_sha256, temperature_sha256, target_sha256;
    std::vector<TargetPoint> points;
    std::vector<Binding> bindings;
    double containment_tolerance_m = 0;
};
struct Sample {
    std::size_t target_id, cell_id, source_cv_id;
    double weight, T_K;
};
struct Result {
    std::string thermal_sha256, temperature_sha256, target_sha256;
    std::string temperature_unit = "K";
    std::vector<Sample> samples;
    std::size_t source_count = 0, covered_points = 0, missing_points = 0, duplicate_ids = 0;
};
// Throws runtime_error on any invalid input; returns no partial result. Samples sorted by
// (target_id, source_cv_id); both keys together must be unique. No implicit mapping.
Result read(const Request& request);
} // namespace chipcae::coupling::external_field
