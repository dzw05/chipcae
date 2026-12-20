#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

// Declaration surface for the acceptance tests. No registered interface changes.
namespace chipcae::mesh::screen_axes::v1 {
struct Error {
    std::string code, field, object, id;
};
template <class T>
using Result = std::variant<T, Error>;

using Rect = std::array<double, 4>;
struct Spot {
    std::string id;
    Rect rect_um;
    double power_W;
};
struct Die {
    std::string id, layer_id, material_id;
    Rect rect_um;
    double power_W;
    std::vector<Spot> spots;
};
struct Layer {
    std::string id;
    double thickness_um;
    std::string material_id;
};
struct Material {
    std::string id, kind; // Empty kind denotes the legacy k_W_mK form.
    std::vector<double> values;
};

// Retain input token type until validation (no coercion to integer).
using BlockId = std::variant<std::int64_t, double, std::string, bool>;
struct Block {
    BlockId id;
    std::string layer_id;
    Rect rect_um;
    std::string material_id;
};
struct MeshInput {
    std::array<double, 2> footprint_um;
    std::vector<Layer> layers;
    std::vector<Material> materials;
    std::vector<Die> dies;
    std::vector<Block> blocks;
    std::optional<std::string> material_evidence; // Preserved input bytes
    std::string resolution_mode = "global_structured";
};
struct AxisSeed {
    std::vector<double> x_m, y_m, z_m;
};
struct Limits {
    std::uint64_t reserved_cells = 1000000, budget_cells = 1000000;
};
using Shape = std::array<std::uint64_t, 3>;
using Cell = std::array<std::int64_t, 3>;
using Bounds = std::array<std::int64_t, 6>;
using Triple = std::array<double, 3>;
struct Region {
    std::int64_t id;
    std::string layer_id, material_id, material_side;
    std::optional<std::string> die_id;
};
struct Tensor {
    std::string material_id;
    std::uint8_t kind;
    Triple diag;
};
struct MeshPlan {
    AxisSeed axes;
    Shape shape;
    std::vector<std::int64_t> block_id, block_source_id, block_region, block_tensor;
    std::vector<Bounds> block_bounds;
    std::vector<Region> regions;
    std::vector<Tensor> tensors;
    std::optional<std::string> material_evidence;
};
struct CellOwner {
    std::int64_t cv, block, region, tensor;
    std::string material_side;
};
struct Box {
    Triple lo, hi;
};
struct Intersection {
    double volume;
    Triple centroid;
};

Result<MeshPlan> plan_mesh(const MeshInput&, const AxisSeed&, Limits);
Result<std::int64_t> checked_cells(Shape, Limits);
Result<std::size_t> checked_bytes(std::uint64_t count, std::uint64_t stride);
std::optional<std::int64_t> cell_id(Shape, Cell);
std::optional<Cell> coordinates(Shape, std::int64_t);
std::optional<std::int64_t> cv_dof(Shape, std::int64_t);
std::optional<std::int64_t> dof_cv(Shape, std::int64_t);
std::optional<std::int64_t> neighbour(Shape, std::int64_t, std::size_t axis, int step);
void visit_cells(const MeshPlan&, const std::function<void(const CellOwner&)>&);
Intersection intersect(Box, Box);
} // namespace chipcae::mesh::screen_axes::v1
