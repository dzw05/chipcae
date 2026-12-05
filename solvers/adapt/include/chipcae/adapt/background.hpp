#pragma once
#include "chipcae/adapt/estimators.hpp"
#include "chipcae/mesh/background/hex_mesh_arrays.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>

namespace chipcae::adapt::private_adapter {
struct CutModel;
struct CutCell;
using Vec3 = std::array<double, 3>;
struct Box {
    Vec3 lower{}, upper{1.0, 1.0, 1.0};
};
struct Cell {
    std::uint64_t id{}, parent{};
    Box box;
    unsigned xy_level{}, z_level{};
    // Conserved cell averages on the WHOLE background volume. Material fractions
    // are transferred state; cut_fraction is recomputed geometry, never inherited.
    double temperature{}, source{}, material_fraction{};
    Vec3 displacement{};
    double cut_fraction{};
    std::shared_ptr<const CutCell> geometry;
};
using Recut = std::function<Result<double>(const Box&)>;
// Compatibility helper; delegates to the production M2 plane cut builder.
Recut axis_plane_cut(std::size_t axis, double coordinate);
enum class Split { InPlane, Thickness, Octree };
struct Request {
    std::uint64_t id{};
    Split split{Split::Octree};
};
class Background {
public:
    static Result<Background> create(Box, const Recut&, std::size_t cell_budget);
    static Result<Background> create(Box, const CutModel&, std::size_t cell_budget);
    // Seed a homogeneous structured M2 background; all parents are freshly cut.
    static Result<Background>
    from_tensor_grid(const mesh::HexMeshArrays&, const CutModel&, std::size_t cell_budget);
    // IDs unique, monotone, never reused. Missing/duplicate requests fail. Output
    // leaves sorted by id; parent IDs refer to the replaced cells. Transactional:
    // budget, balance, recut or transfer failure leaves this object unchanged.
    Result<bool> refine(std::span<const Request>, const Recut&);
    Result<bool> refine(std::span<const Request>, const CutModel&);
    const std::vector<Cell>& leaves() const { return leaves_; }
    Result<bool> set_averages(std::span<const Cell> keyed_values);
    bool balanced() const;

private:
    std::vector<Cell> leaves_;
    std::uint64_t next_id_{1};
    std::size_t budget_{};
};
double volume(const Box&);
} // namespace chipcae::adapt::private_adapter
