#include "chipcae/adapt/background.hpp"

#include "chipcae/adapt/m2_recut.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>

namespace chipcae::adapt::private_adapter {
namespace {
template <class T>
Result<T> fail(const char* reason) {
    return {std::nullopt, reason};
}
bool valid(const Box& box) {
    for (std::size_t a = 0; a < 3; ++a)
        if (!std::isfinite(box.lower[a]) || !std::isfinite(box.upper[a]) ||
            !(box.upper[a] > box.lower[a]))
            return false;
    return std::isfinite(volume(box)) && volume(box) > 0.0;
}
bool fraction(double value) {
    return std::isfinite(value) && value >= 0.0 && value <= 1.0;
}
bool valid_state(const Cell& cell) {
    return std::isfinite(cell.temperature) && std::isfinite(cell.source) &&
           fraction(cell.material_fraction) &&
           std::all_of(cell.displacement.begin(), cell.displacement.end(), [](double value) {
               return std::isfinite(value);
           });
}
bool contact(const Box& a, const Box& b) {
    for (std::size_t axis = 0; axis < 3; ++axis)
        if (a.lower[axis] > b.upper[axis] || b.lower[axis] > a.upper[axis])
            return false;
    return true;
}
unsigned mask(Split split) {
    switch (split) {
    case Split::InPlane:
        return 1;
    case Split::Thickness:
        return 2;
    case Split::Octree:
        return 3;
    }
    return 0;
}
// Stronger than face-only balance: closed-cell contacts include edges/corners,
// and BOTH directional refinement levels must differ by at most one.
std::map<std::uint64_t, unsigned> balance_requests(const std::vector<Cell>& cells) {
    std::map<std::uint64_t, unsigned> requests;
    // A global directional spread <=1 certifies every possible contact,
    // including edges and corners, without the quadratic contact scan.
    if (!cells.empty()) {
        unsigned xy_min = cells.front().xy_level, xy_max = xy_min;
        unsigned z_min = cells.front().z_level, z_max = z_min;
        for (const auto& c : cells) {
            xy_min = std::min(xy_min, c.xy_level);
            xy_max = std::max(xy_max, c.xy_level);
            z_min = std::min(z_min, c.z_level);
            z_max = std::max(z_max, c.z_level);
        }
        if (xy_max - xy_min <= 1 && z_max - z_min <= 1)
            return requests;
    }
    for (std::size_t i = 0; i < cells.size(); ++i) {
        for (std::size_t j = i + 1; j < cells.size(); ++j) {
            const auto& a = cells[i];
            const auto& b = cells[j];
            if (!contact(a.box, b.box))
                continue;
            if (a.xy_level > b.xy_level && a.xy_level - b.xy_level > 1)
                requests[b.id] |= 1;
            if (b.xy_level > a.xy_level && b.xy_level - a.xy_level > 1)
                requests[a.id] |= 1;
            if (a.z_level > b.z_level && a.z_level - b.z_level > 1)
                requests[b.id] |= 2;
            if (b.z_level > a.z_level && b.z_level - a.z_level > 1)
                requests[a.id] |= 2;
        }
    }
    return requests;
}
Result<bool> split(std::vector<Cell>& cells,
                   const std::map<std::uint64_t, unsigned>& requests,
                   std::uint64_t& next_id,
                   std::size_t budget) {
    std::size_t next_size = cells.size();
    for (const auto& [id, flags] : requests) {
        (void)id;
        const std::size_t children = (flags & 1 ? 4 : 1) * (flags & 2 ? 2 : 1);
        if (next_size > budget || children - 1 > budget - next_size)
            return fail<bool>("refinement/balance exceeds cell budget");
        next_size += children - 1;
    }
    std::vector<Cell> output;
    output.reserve(next_size);
    for (const auto& cell : cells) {
        const auto found = requests.find(cell.id);
        if (found == requests.end()) {
            output.push_back(cell);
            continue;
        }
        const unsigned flags = found->second;
        const unsigned xy = flags & 1 ? 2 : 1, z = flags & 2 ? 2 : 1;
        Vec3 middle;
        for (std::size_t a = 0; a < 3; ++a) {
            middle[a] = std::midpoint(cell.box.lower[a], cell.box.upper[a]);
            const bool bisect = a < 2 ? xy > 1 : z > 1;
            if (bisect && !(middle[a] > cell.box.lower[a] && middle[a] < cell.box.upper[a]))
                return fail<bool>("background bisection exhausted floating-point resolution");
        }
        if ((xy > 1 && cell.xy_level == std::numeric_limits<unsigned>::max()) ||
            (z > 1 && cell.z_level == std::numeric_limits<unsigned>::max()))
            return fail<bool>("refinement level overflow");
        for (unsigned i = 0; i < xy; ++i) {
            for (unsigned j = 0; j < xy; ++j) {
                for (unsigned k = 0; k < z; ++k) {
                    if (next_id == std::numeric_limits<std::uint64_t>::max())
                        return fail<bool>("background ID space exhausted");
                    Cell child = cell; // conservative P0 injection, all averages
                    child.id = next_id++;
                    child.parent = cell.id;
                    child.xy_level += xy > 1;
                    child.z_level += z > 1;
                    const std::array<unsigned, 3> index{i, j, k};
                    for (std::size_t a = 0; a < 3; ++a) {
                        const bool bisect = a < 2 ? xy > 1 : z > 1;
                        if (bisect) {
                            child.box.lower[a] = index[a] > 0 ? middle[a] : cell.box.lower[a];
                            child.box.upper[a] = index[a] > 0 ? cell.box.upper[a] : middle[a];
                        }
                    }
                    child.cut_fraction = std::numeric_limits<double>::quiet_NaN();
                    child.geometry.reset();
                    if (!valid(child.box))
                        return fail<bool>("invalid refined box");
                    output.push_back(child);
                }
            }
        }
    }
    std::sort(
        output.begin(), output.end(), [](const Cell& a, const Cell& b) { return a.id < b.id; });
    cells = std::move(output);
    return {true, {}};
}
} // namespace

double volume(const Box& b) {
    return (b.upper[0] - b.lower[0]) * (b.upper[1] - b.lower[1]) * (b.upper[2] - b.lower[2]);
}
Recut axis_plane_cut(std::size_t axis, double coordinate) {
    return [axis, coordinate](const Box& b) -> Result<double> {
        if (axis >= 3 || !std::isfinite(coordinate) || !valid(b))
            return fail<double>("invalid implicit plane or background box");
        CutModel model;
        std::array<double, 3> normal{};
        normal[axis] = 1;
        model.geometry.planes = {{0, normal, coordinate}};
        const auto cut = recut_m2(b, model);
        if (!cut)
            return {std::nullopt, cut.error};
        return {cut.value->fraction, {}};
    };
}
Result<Background> Background::create(Box box, const Recut& recut, std::size_t budget) {
    if (!valid(box) || !recut || budget == 0)
        return fail<Background>("invalid Cartesian background inputs");
    const auto cut = recut(box);
    if (!cut || !fraction(*cut.value))
        return fail<Background>("root recut failed or returned an invalid volume fraction");
    Background mesh;
    mesh.budget_ = budget;
    Cell root;
    root.id = mesh.next_id_++;
    root.box = box;
    root.cut_fraction = *cut.value;
    mesh.leaves_.push_back(root);
    return {std::move(mesh), {}};
}
Result<bool> Background::set_averages(std::span<const Cell> values) {
    if (values.size() != leaves_.size())
        return fail<bool>("every leaf must have one keyed state");
    auto updated = leaves_;
    std::vector<bool> seen(leaves_.size());
    for (const auto& cell : values) {
        const auto found = std::lower_bound(
            updated.begin(), updated.end(), cell.id, [](const Cell& c, std::uint64_t id) {
                return c.id < id;
            });
        if (found == updated.end() || found->id != cell.id || !valid_state(cell))
            return fail<bool>("unknown ID or invalid conservative state");
        const auto index = static_cast<std::size_t>(found - updated.begin());
        if (seen[index])
            return fail<bool>("duplicate conservative state ID");
        seen[index] = true;
        found->temperature = cell.temperature;
        found->source = cell.source;
        found->material_fraction = cell.material_fraction;
        found->displacement = cell.displacement;
    }
    leaves_ = std::move(updated);
    return {true, {}};
}
bool Background::balanced() const {
    return balance_requests(leaves_).empty();
}
Result<bool> Background::refine(std::span<const Request> requests, const Recut& recut) {
    if (requests.empty() || !recut)
        return fail<bool>("refinement requires requests and a recut hook");
    auto updated = leaves_;
    auto next_id = next_id_;
    std::map<std::uint64_t, unsigned> pending;
    for (const auto& request : requests) {
        const auto found = std::lower_bound(
            updated.begin(), updated.end(), request.id, [](const Cell& c, std::uint64_t id) {
                return c.id < id;
            });
        if (found == updated.end() || found->id != request.id || mask(request.split) == 0 ||
            !pending.emplace(request.id, mask(request.split)).second)
            return fail<bool>("missing/duplicate refinement ID or invalid split mode");
    }
    while (!pending.empty()) {
        const auto refined = split(updated, pending, next_id, budget_);
        if (!refined)
            return refined;
        pending = balance_requests(updated);
    }
    // Recut ALL output geometry, including unchanged leaves. No interpolated old
    // cut geometry is observable, and any failed cut rolls back the entire call.
    for (auto& cell : updated) {
        const auto cut = recut(cell.box);
        if (!cut || !fraction(*cut.value))
            return fail<bool>("recut failed or returned a nonfinite/out-of-range fraction");
        cell.cut_fraction = *cut.value;
        cell.geometry.reset();
    }
    leaves_ = std::move(updated);
    next_id_ = next_id;
    return {true, {}};
}
} // namespace chipcae::adapt::private_adapter
