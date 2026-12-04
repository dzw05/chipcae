#pragma once
#include "chipcae/adapt/cutcell/octree.hpp"

namespace chipcae::adapt::cutcell {
inline constexpr double kThetaMerge = .25;
struct FaceRef {
    std::size_t face{};
    int sign{1};
};
struct Face {
    std::vector<std::size_t> vertices;
    std::vector<std::size_t> owners; // ascending cell indices, one or two; normal out of owners[0]
    Vec3 normal{}, centroid{};
    double area{};
};
struct Piece {
    std::uint64_t leaf{};
    int material{};
    double volume{}, background_volume{};
    Vec3 centroid{};
    std::vector<std::vector<std::size_t>> polygons; // outward, convex, retain for exact quadrature
};
struct Cell {
    int material{};
    double volume{}, background_volume{};
    Vec3 centroid{};
    std::vector<std::size_t> vertices, pieces; // sorted unique indices
    std::vector<std::uint64_t> leaves;         // sorted unique stable background ids
    std::vector<FaceRef> faces;
};
struct Mesh {
    Box domain;
    Geometry geometry;
    double merge_fraction{kThetaMerge};
    Background background; // retained hierarchy for locating old-field projections
    std::vector<Vec3> vertices;
    std::vector<Face> faces;
    std::vector<Piece> pieces;
    std::vector<Cell> cells;
    std::size_t merged_count{}, isolated_small_count{};
};
Result<Mesh> build_mesh(const Background&, const Geometry&, double theta_merge = kThetaMerge);
Result<bool> validate_material_cells(const Mesh&);
std::uint64_t fingerprint(const Mesh&);
struct PolyhedralRefiner {
    Result<Mesh> refine(const Mesh&, std::span<const std::size_t>) const;
};
} // namespace chipcae::adapt::cutcell
