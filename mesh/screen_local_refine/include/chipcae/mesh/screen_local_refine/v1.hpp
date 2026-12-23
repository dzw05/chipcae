#pragma once
#include <array>
#include <chipcae/core/error_code.hpp>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace chipcae::mesh::screen_local_refine {
using Vec = std::array<double, 3>;
struct Box {
    Vec lo{}, hi{};
    bool operator==(const Box&) const = default;
};
struct Block {
    std::size_t id{}, layer{}, material{};
    std::string source;
    std::array<std::vector<double>, 3> axes;
    bool operator==(const Block&) const = default;
};
struct Source {
    std::string id;
    Box box;
    double density{};
};
struct PatchInputV1 {
    std::vector<Block> blocks;
    std::vector<std::size_t> layers, materials;
    std::size_t selected_layer{};
    std::vector<Box> selections;
    Vec step{1, 1, 1};
    std::size_t cell_budget{std::numeric_limits<std::size_t>::max()};
    std::size_t face_budget{std::numeric_limits<std::size_t>::max()};
    std::size_t byte_budget{std::numeric_limits<std::size_t>::max()};
};
struct Cell {
    Box box;
    std::size_t block{}, local{}, original{};
    bool selected{};
    bool operator==(const Cell&) const = default;
};
struct PatchMeshV1 {
    bool ok{}, skipped{}, eligible{};
    std::string error, reason;
    chipcae::ErrorCode code{};
    std::vector<Block> blocks;
    std::vector<Cell> cells;
};
struct Face {
    std::size_t left{}, right{}, left_local{}, right_local{};
    double area{};
    Vec normal{};
};
struct TransitionsV1 {
    bool ok{};
    std::vector<Face> faces;
    std::vector<std::vector<std::size_t>> adjacency;
};
struct ProjectionEntry {
    std::size_t source{}, cell{};
    double volume{}, power{};
    Vec center{}, geometric_moment{}, load_moment{};
};
struct ProjectionV1 {
    bool ok{};
    std::vector<ProjectionEntry> entries;
};
struct FaceSidesV1 {
    bool ok{};
    double temperature{}, left_outward{}, right_outward{};
};
struct EvidenceItem {
    std::string quantity, status, reason, provenance, owner;
    double raw{}, absolute_difference{}, relative_difference{};
};
struct EvidenceV1 {
    bool eligible{};
    std::vector<EvidenceItem> items;
};
PatchMeshV1 build_patch(const PatchInputV1&);
TransitionsV1 build_transitions(const PatchMeshV1&);
ProjectionV1 project_sources(const PatchMeshV1&, const std::vector<Source>&);
FaceSidesV1
recover_face_sides(double area, double k1, double d1, double k2, double d2, double t1, double t2);
EvidenceV1 collect_evidence(const PatchMeshV1&, const ProjectionV1&);
} // namespace chipcae::mesh::screen_local_refine
