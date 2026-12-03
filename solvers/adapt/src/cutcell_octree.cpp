#include "chipcae/adapt/cutcell/octree.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <numeric>

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell {
namespace {
unsigned flags(Split s) {
    switch (s) {
    case Split::InPlane:
        return 1;
    case Split::Thickness:
        return 2;
    case Split::Octree:
        return 3;
    }
    return 0;
}
std::map<std::uint64_t, unsigned> balance(const std::vector<Leaf>& cells) {
    std::vector<std::size_t> order(cells.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](auto i, auto j) {
        return cells[i].box.lower[0] < cells[j].box.lower[0];
    });
    std::map<std::uint64_t, unsigned> pending;
    for (std::size_t ii = 0; ii < order.size(); ++ii) {
        const auto& a = cells[order[ii]];
        for (std::size_t jj = ii + 1; jj < order.size(); ++jj) {
            const auto& b = cells[order[jj]];
            if (b.box.lower[0] > a.box.upper[0])
                break;
            bool contact = true;
            for (std::size_t d = 1; d < 3; ++d)
                contact =
                    contact && a.box.lower[d] <= b.box.upper[d] && b.box.lower[d] <= a.box.upper[d];
            if (!contact)
                continue;
            if (a.xy_level > b.xy_level + 1)
                pending[b.id] |= 1;
            if (b.xy_level > a.xy_level + 1)
                pending[a.id] |= 1;
            if (a.z_level > b.z_level + 1)
                pending[b.id] |= 2;
            if (b.z_level > a.z_level + 1)
                pending[a.id] |= 2;
        }
    }
    return pending;
}
} // namespace
Result<Background> Background::create(Box box,
                                      const std::array<std::vector<double>, 3>& seed,
                                      std::size_t budget,
                                      std::vector<double> layers) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::Octree);
    std::size_t count = 1;
    for (std::size_t d = 0; d < 3; ++d) {
        if (seed[d].size() < 2 || !std::isfinite(box.lower[d]) || !std::isfinite(box.upper[d]) ||
            !(box.upper[d] > box.lower[d]) || seed[d].front() != box.lower[d] ||
            seed[d].back() != box.upper[d])
            return {std::nullopt, "seed must span the finite domain exactly"};
        for (std::size_t i = 1; i < seed[d].size(); ++i)
            if (!std::isfinite(seed[d][i]) || !(seed[d][i] > seed[d][i - 1]))
                return {std::nullopt, "seed coordinates must be finite and strictly increasing"};
        if (count > budget / (seed[d].size() - 1))
            return {std::nullopt, "seed exceeds cell budget"};
        count *= seed[d].size() - 1;
    }
    for (double z : layers)
        if (!std::isfinite(z) || !std::binary_search(seed[2].begin(), seed[2].end(), z))
            return {std::nullopt, "layer interface is not a background seed plane"};
    Background result;
    result.domain_ = box;
    result.budget_ = budget;
    for (std::size_t i = 1; i < seed[0].size(); ++i)
        for (std::size_t j = 1; j < seed[1].size(); ++j)
            for (std::size_t k = 1; k < seed[2].size(); ++k)
                result.leaves_.push_back({result.next_id_++,
                                          0,
                                          {{seed[0][i - 1], seed[1][j - 1], seed[2][k - 1]},
                                           {seed[0][i], seed[1][j], seed[2][k]}},
                                          0,
                                          0});
    for (const auto& leaf : result.leaves_) {
        result.roots_.push_back(leaf.id);
        result.nodes_.push_back({leaf, {}});
    }
    return {std::move(result), {}};
}
bool Background::balanced() const {
    return balance(leaves_).empty();
}
Result<bool> Background::refine(std::span<const Request> requests) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::Octree);
    if (requests.empty())
        return {std::nullopt, "empty refinement request"};
    auto cells = leaves_;
    auto nodes = nodes_;
    auto next = next_id_;
    std::map<std::uint64_t, unsigned> pending;
    for (const auto& r : requests) {
        const auto it = std::lower_bound(
            cells.begin(), cells.end(), r.id, [](const auto& c, auto id) { return c.id < id; });
        if (it == cells.end() || it->id != r.id || !flags(r.split) ||
            !pending.emplace(r.id, flags(r.split)).second)
            return {std::nullopt, "unknown or duplicate leaf id, or invalid split"};
    }
    while (!pending.empty()) {
        std::size_t size = cells.size();
        for (const auto& [id, f] : pending) {
            (void)id;
            const std::size_t added = (f & 1 ? 4 : 1) * (f & 2 ? 2 : 1) - 1;
            if (size > budget_ || added > budget_ - size)
                return {std::nullopt, "refinement/balance exceeds cell budget"};
            size += added;
        }
        std::vector<Leaf> output;
        output.reserve(size);
        for (const auto& c : cells) {
            const auto it = pending.find(c.id);
            if (it == pending.end()) {
                output.push_back(c);
                continue;
            }
            const unsigned xy = it->second & 1 ? 2 : 1, z = it->second & 2 ? 2 : 1;
            Vec3 middle;
            for (std::size_t d = 0; d < 3; ++d) {
                middle[d] = std::midpoint(c.box.lower[d], c.box.upper[d]);
                if ((d < 2 ? xy : z) > 1 &&
                    !(middle[d] > c.box.lower[d] && middle[d] < c.box.upper[d]))
                    return {std::nullopt, "bisection exhausted coordinate precision"};
            }
            if (c.xy_level == std::numeric_limits<unsigned>::max() ||
                c.z_level == std::numeric_limits<unsigned>::max())
                return {std::nullopt, "refinement level overflow"};
            for (unsigned i = 0; i < xy; ++i)
                for (unsigned j = 0; j < xy; ++j)
                    for (unsigned k = 0; k < z; ++k) {
                        if (next == std::numeric_limits<std::uint64_t>::max())
                            return {std::nullopt, "leaf id overflow"};
                        Leaf child{next++, c.id, c.box, c.xy_level + (xy > 1), c.z_level + (z > 1)};
                        const std::array<unsigned, 3> index{i, j, k};
                        for (std::size_t d = 0; d < 3; ++d)
                            if ((d < 2 ? xy : z) > 1) {
                                child.box.lower[d] = index[d] ? middle[d] : c.box.lower[d];
                                child.box.upper[d] = index[d] ? c.box.upper[d] : middle[d];
                            }
                        nodes.push_back({child, {}});
                        nodes[static_cast<std::size_t>(c.id - 1)].children.push_back(child.id);
                        output.push_back(child);
                    }
        }
        std::sort(
            output.begin(), output.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        cells = std::move(output);
        pending = balance(cells);
    }
    leaves_ = std::move(cells);
    nodes_ = std::move(nodes);
    next_id_ = next;
    return {true, {}};
}
} // namespace chipcae::adapt::cutcell

namespace chipcae::adapt::cutcell {
Result<std::vector<std::uint64_t>> Background::locate(const Vec3& point, double tolerance) const {
    if (!std::isfinite(norm(point)) || !std::isfinite(tolerance) || tolerance < 0)
        return {std::nullopt, "invalid octree point/tolerance"};
    std::vector<std::uint64_t> pending = roots_, found;
    while (!pending.empty()) {
        const auto id = pending.back();
        pending.pop_back();
        const auto& node = nodes_[static_cast<std::size_t>(id - 1)];
        bool inside = true;
        for (std::size_t d = 0; d < 3; ++d)
            inside = inside && point[d] >= node.leaf.box.lower[d] - tolerance &&
                     point[d] <= node.leaf.box.upper[d] + tolerance;
        if (!inside)
            continue;
        if (node.children.empty())
            found.push_back(id);
        else
            pending.insert(pending.end(), node.children.begin(), node.children.end());
    }
    std::sort(found.begin(), found.end());
    return {std::move(found), {}};
}
} // namespace chipcae::adapt::cutcell

namespace chipcae::adapt::cutcell {
Result<Background> Background::uniformly_refined() const {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::Octree);
    if (leaves_.empty() || leaves_.size() > std::numeric_limits<std::size_t>::max() / 8)
        return {std::nullopt, "invalid uniform dual refinement capacity"};
    auto copy = *this;
    copy.budget_ = 8 * leaves_.size();
    std::vector<Request> requests;
    for (const auto& leaf : leaves_)
        requests.push_back({leaf.id, Split::Octree});
    const auto refined = copy.refine(requests);
    if (!refined)
        return {std::nullopt, refined.error};
    return {std::move(copy), {}};
}
} // namespace chipcae::adapt::cutcell
