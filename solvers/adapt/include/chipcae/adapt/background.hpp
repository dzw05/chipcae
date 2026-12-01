#pragma once
#include "chipcae/adapt/estimators.hpp"

#include <array>
#include <cstdint>
#include <functional>

namespace chipcae::adapt::private_adapter {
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
};
using Recut = std::function<Result<double>(const Box&)>;
// Exact implicit half-space cut x_axis <= coordinate; useful independent adapter.
Recut axis_plane_cut(std::size_t axis, double coordinate);
enum class Split { InPlane, Thickness, Octree };
struct Request {
    std::uint64_t id{};
    Split split{Split::Octree};
};
class Background {
public:
    static Result<Background> create(Box, const Recut&, std::size_t cell_budget);
    // IDs unique, monotone, never reused. Missing/duplicate requests fail. Output
    // leaves sorted by id; parent IDs refer to the replaced cells. Transactional:
    // budget, balance, recut or transfer failure leaves this object unchanged.
    Result<bool> refine(std::span<const Request>, const Recut&);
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
