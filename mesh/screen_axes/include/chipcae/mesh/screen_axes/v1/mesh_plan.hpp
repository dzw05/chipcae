#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

// Internal versioned objects for the global structured screen mesh (I25 v3.2).
namespace chipcae::mesh::screen_axes::v1 {
struct Error {
    std::string code, field, object, id;
};
template <class T>
using Result = std::variant<T, Error>;

// Global integer micrometres in left, bottom, right, top order.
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
// Projection of an input case. IDs are nonempty and unique per type (including
// spots across dies). Layers run bottom to top, blocks in increasing numeric
// ID order. The adapter handles wire types, evidence schema/source binding and
// power accounting. Preserve the complete evidence object if supplied.
struct MeshInput {
    std::array<double, 2> footprint_um;
    std::vector<Layer> layers;
    std::vector<Material> materials;
    std::vector<Die> dies;
    std::vector<Block> blocks;
    std::optional<std::string> material_evidence; // Preserved input bytes
    std::string resolution_mode = "global_structured";
};
// Additional strictly increasing in-domain planes in metres. An empty
// component requests only the mandatory geometry planes for that axis.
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
// Columns are owned and contiguous, borrowable as spans while the plan lives.
// Block rows follow I25 audit-data §5.2. Regions are numbered by first block
// occurrence, with model-local side "region-<row>". Only the same layer's
// background may recur. Tensors are keyed by used material ID in byte order.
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
// c = ((j * nx + i) * nz + k), CV and DOF are identical. Invalid shapes,
// indices and steps, and neighbours beyond the domain, return nullopt.
std::optional<std::int64_t> cell_id(Shape, Cell);
std::optional<Cell> coordinates(Shape, std::int64_t);
std::optional<std::int64_t> cv_dof(Shape, std::int64_t);
std::optional<std::int64_t> dof_cv(Shape, std::int64_t);
std::optional<std::int64_t> neighbour(Shape, std::int64_t, std::size_t axis, int step);
// Stream an unmodified successful plan in increasing CV order.
void visit_cells(const MeshPlan&, const std::function<void(const CellOwner&)>&);
// Finite ordered boxes in common units. Zero volume and centroid for contact
// or disjoint support.
Intersection intersect(Box, Box);
} // namespace chipcae::mesh::screen_axes::v1
