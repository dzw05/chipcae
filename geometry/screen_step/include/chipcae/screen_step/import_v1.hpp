#pragma once
#include "chipcae/geometry/assembly.hpp"
#include "chipcae/geometry/step_import.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>
namespace chipcae::screen_step {
using BlockId = std::variant<double, std::string, bool>;
struct ObjectV1 {
    std::string id, occurrence, layer, material;
    bool die = false;
    BlockId block_id = 1.0;
    std::array<double, 6> bounds_um{};
    double power = 0;
};
struct ImportRequestV1 {
    geometry::StepImportResult imported;
    std::vector<geometry::PlacedPart> placed;
    std::vector<ObjectV1> objects;
    std::vector<std::string> layers{"L1", "L2"}, materials{"M1", "M2"};
    std::array<std::vector<double>, 3> axes_um;
    bool material_evidence = true, checker_lock = false;
    std::vector<std::string> source_spots, refinement;
};
struct FinalBlockV1 {
    std::int64_t id{}, source{};
    std::array<std::int64_t, 6> bounds{};
    std::string region, material, die;
    bool operator==(const FinalBlockV1&) const = default;
};
struct ResultV1 {
    std::string code;
    std::vector<ObjectV1> boxes;
    std::vector<FinalBlockV1> blocks;
    bool eligible = false;
};
std::string encode_f8(const std::vector<double>&);
std::vector<double> decode_f8(const std::string&);
ResultV1 recognize_boxes(const ImportRequestV1&);
ResultV1 resolve_materials(const ImportRequestV1&);
} // namespace chipcae::screen_step
