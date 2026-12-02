#pragma once
#include "chipcae/adapt/cutcell/geometry.hpp"

namespace chipcae::adapt::cutcell {
enum class Split { InPlane, Thickness, Octree };
struct Leaf {
    std::uint64_t id{}, parent{};
    Box box;
    unsigned xy_level{}, z_level{};
};
struct Request {
    std::uint64_t id{};
    Split split{Split::Octree};
};
class Background {
public:
    static Result<Background> create(Box,
                                     const std::array<std::vector<double>, 3>& seed,
                                     std::size_t budget,
                                     std::vector<double> layer_planes = {});
    // Transactional, unique existing IDs, monotone IDs, stable id order. Balance includes corners.
    Result<bool> refine(std::span<const Request>);
    const std::vector<Leaf>& leaves() const { return leaves_; }
    bool balanced() const;
    const Box& domain() const { return domain_; }

private:
    Box domain_;
    std::vector<Leaf> leaves_;
    std::uint64_t next_id_{1};
    std::size_t budget_{};
};
} // namespace chipcae::adapt::cutcell
