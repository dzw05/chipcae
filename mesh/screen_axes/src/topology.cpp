#include "detail.hpp"

#include <algorithm>
#include <limits>
#include <numeric>

namespace chipcae::mesh::screen_axes::v1 {
using detail::Id;

Result<Id> checked_cells(Shape shape, Limits limits) {
    std::uint64_t count = 1;
    for (auto n : shape) {
        if (!n || n > std::numeric_limits<Id>::max() / count)
            return detail::invalid("/shape");
        count *= n;
    }
    if (count > std::min({std::uint64_t{1000000}, limits.reserved_cells, limits.budget_cells}))
        return Error{"BUDGET_EXCEEDED", "/budget/mesh_cells", "case", ""};
    return static_cast<Id>(count);
}

Result<std::size_t> checked_bytes(std::uint64_t count, std::uint64_t stride) {
    if (stride && count > std::numeric_limits<std::size_t>::max() / stride)
        return detail::invalid("/bytes");
    return static_cast<std::size_t>(count * stride);
}

std::optional<Id> cell_id(Shape shape, Cell xyz) {
    if (!std::holds_alternative<Id>(checked_cells(shape, {})))
        return {};
    for (std::size_t a = 0; a < 3; ++a)
        if (xyz[a] < 0 || static_cast<std::uint64_t>(xyz[a]) >= shape[a])
            return {};
    auto [i, j, k] = xyz;
    return (j * static_cast<Id>(shape[0]) + i) * static_cast<Id>(shape[2]) + k;
}

std::optional<Id> cv_dof(Shape shape, Id c) {
    auto total = checked_cells(shape, {});
    if (auto n = std::get_if<Id>(&total); n && c >= 0 && c < *n)
        return c;
    return {};
}

std::optional<Id> dof_cv(Shape shape, Id d) {
    return cv_dof(shape, d);
}

std::optional<Cell> coordinates(Shape shape, Id c) {
    if (!cv_dof(shape, c))
        return {};
    const Id nx = static_cast<Id>(shape[0]), nz = static_cast<Id>(shape[2]);
    return Cell{(c / nz) % nx, (c / nz) / nx, c % nz};
}

std::optional<Id> neighbour(Shape shape, Id c, std::size_t axis, int step) {
    auto xyz = coordinates(shape, c);
    if (!xyz || axis >= 3 || (step != -1 && step != 1))
        return {};
    (*xyz)[axis] += step;
    return cell_id(shape, *xyz);
}

// Blocks are already ordered by layer and start row. Keep only the x runs
// crossing the current y strip in each layer, never a cell ownership array.
namespace {
struct LayerCursor {
    std::size_t next, end;
    std::map<Id, std::size_t> active;
    decltype(active)::const_iterator run;

    void begin_strip(std::span<const Bounds> bounds, Id j) {
        std::erase_if(active, [&](const auto& item) { return bounds[item.second][3] == j; });
        while (next < end && bounds[next][2] == j) {
            active.emplace(bounds[next][0], next);
            ++next;
        }
        run = active.begin();
    }
};
} // namespace

void visit_cells(const MeshPlan& p, const std::function<void(const CellOwner&)>& visit) {
    std::vector<LayerCursor> layers;
    for (std::size_t b = 0; b < p.block_bounds.size(); ++b) {
        if (!b || p.block_bounds[b][4] != p.block_bounds[b - 1][4])
            layers.push_back({b, b, {}, {}});
        layers.back().end = b + 1;
    }

    Id c = 0;
    for (Id j = 0; j < static_cast<Id>(p.shape[1]); ++j) {
        for (auto& layer : layers)
            layer.begin_strip(p.block_bounds, j);
        for (Id i = 0; i < static_cast<Id>(p.shape[0]); ++i) {
            for (auto& layer : layers) {
                // Successful plans cover every strip. Also tolerate an exhausted
                // cursor without dereferencing the end iterator.
                if (layer.run == layer.active.end())
                    continue;
                const auto b = layer.run->second;
                const auto& bounds = p.block_bounds[b];
                const auto& region = p.regions[static_cast<std::size_t>(p.block_region[b])];
                for (Id k = bounds[4]; k < bounds[5]; ++k)
                    visit({c++, p.block_id[b], region.id, p.block_tensor[b], region.material_side});
                if (i + 1 == bounds[1])
                    ++layer.run;
            }
        }
    }
}

Intersection intersect(Box a, Box b) {
    Intersection cut{1., {}};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double lo = std::max(a.lo[axis], b.lo[axis]);
        const double hi = std::min(a.hi[axis], b.hi[axis]);
        if (!(lo < hi))
            return {};
        cut.volume *= hi - lo;
        cut.centroid[axis] = std::midpoint(lo, hi);
    }
    return cut;
}
} // namespace chipcae::mesh::screen_axes::v1
