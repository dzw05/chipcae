#pragma once
#include <array>
#include <cstdint>
#include <jsoncons/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace chipcae::mesh::screen_patch_check::v1 {
using Json = jsoncons::json;
using Index = std::int64_t;
using Box = std::array<Index, 6>;
using Vec = std::array<double, 3>;
using Rect = std::array<Index, 4>;
struct Block {
    Index source;
    Box box;
    std::string layer, material;
};
struct Cell {
    Block region;
    Index id, original;
    double temperature;
};
struct Face {
    Index id, plane, left, right;
    int axis;
    Rect rect;
    std::array<int, 3> normal;
    double flux;
};
struct InputV1 {
    Box domain;
    std::array<Index, 3> shape;
    double scale, a;
    Vec k, b;
    std::vector<Block> blocks;
    std::vector<Box> patches;
    std::vector<Cell> cells;
    std::vector<Face> faces;
    // Views live only during a synchronous check.
    const Json& document;
    explicit InputV1(const Json& value) : document(value) {}
};
struct ValidationReport {
    bool valid;
    std::string reason;
};
struct ReportV1 {
    Json items = Json::array();
    Json comparisons = Json::array();
    bool failed = false;
    bool unverified = false;
};
Json parse(std::string_view text);
InputV1 decode(const Json& value);
ValidationReport validate_input(std::string_view text);
ValidationReport validate_input(const InputV1& input);
ReportV1 check_candidate(const InputV1& input, const std::string& case_id);
Json run(const Json& value, const std::string& case_id);
Json invalid(const std::string& id, const std::string& reason);
} // namespace chipcae::mesh::screen_patch_check::v1
