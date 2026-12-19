#pragma once
#include "chipcae/schema/stack.hpp"

#include <clipper2/clipper.h>
#include <cmath>
#include <stdexcept>
namespace chipcae::mesh::copper_detail {
// Keep the shared validation order and original integer ring traversal unchanged.
inline Clipper2Lib::Paths64 native_copper_paths(const PolysetLayer& layer, Real dbu_m) {
    if (!std::isfinite(dbu_m) || !(dbu_m > 0))
        throw std::invalid_argument("copper database unit must be finite and positive");
    if (layer.ring_offsets.size() < 2 || layer.coordinates.size() % 2 != 0)
        throw std::invalid_argument("invalid polyset geometry");
    const auto point_count = layer.coordinates.size() / 2;
    if (layer.ring_offsets.front() != 0 || layer.ring_offsets.back() < 0 ||
        static_cast<std::uint64_t>(layer.ring_offsets.back()) != point_count)
        throw std::invalid_argument("invalid polyset ring offsets");
    // Validate the entire array before constructing any polygon paths.
    for (std::size_t i = 0; i < layer.ring_offsets.size(); ++i) {
        const auto offset = layer.ring_offsets[i];
        if (offset < 0 || static_cast<std::uint64_t>(offset) > point_count ||
            (i > 0 && offset <= layer.ring_offsets[i - 1]))
            throw std::invalid_argument("invalid polyset ring offsets");
    }
    Clipper2Lib::Paths64 paths;
    for (std::size_t r = 0; r + 1 < layer.ring_offsets.size(); ++r) {
        const auto begin = layer.ring_offsets[r], end = layer.ring_offsets[r + 1];
        if (end - begin < 3)
            continue;
        auto& path = paths.emplace_back();
        path.reserve(static_cast<std::size_t>(end - begin));
        for (auto point = static_cast<std::size_t>(begin); point < static_cast<std::size_t>(end);
             ++point)
            path.emplace_back(layer.coordinates[2 * point], layer.coordinates[2 * point + 1]);
    }
    return paths;
}

using Point = std::array<long double, 2>;
// Order by the interpolation axis only. Never change the winding used by the sweep.
inline long double canonical_at(const Point& a, const Point& b, std::size_t axis, long double u) {
    const bool forward = a[axis] < b[axis];
    const auto& lo = forward ? a : b;
    const auto& hi = forward ? b : a;
    if (u <= lo[axis])
        return lo[1 - axis];
    if (u >= hi[axis])
        return hi[1 - axis];
    const auto t = (u - lo[axis]) / (hi[axis] - lo[axis]);
    return lo[1 - axis] + t * (hi[1 - axis] - lo[1 - axis]);
}

// Cell-local half-plane clipping shared by the independent column reference
// and the structured projection. Keep signed edges, including hole boundaries.
inline std::vector<Point>
clip_ring(const Clipper2Lib::Path64& ring, Point low, Point high, bool canonical = false) {
    std::vector<Point> clipped;
    clipped.reserve(ring.size());
    for (const auto& p : ring)
        clipped.push_back(
            {static_cast<long double>(p.x) - low[0], static_cast<long double>(p.y) - low[1]});
    for (std::size_t axis = 0; axis < 2; ++axis) {
        for (const bool upper : {false, true}) {
            if (clipped.empty())
                break;
            const long double edge = upper ? high[axis] - low[axis] : 0;
            const auto inside = [&](const Point& p) {
                return upper ? p[axis] <= edge : p[axis] >= edge;
            };
            std::vector<Point> output;
            auto previous = clipped.back();
            bool previous_inside = inside(previous);
            for (const auto& current : clipped) {
                const bool current_inside = inside(current);
                if (current_inside != previous_inside) {
                    Point crossing = previous;
                    crossing[axis] = edge;
                    if (canonical) {
                        crossing[1 - axis] = canonical_at(previous, current, axis, edge);
                    } else {
                        // Preserve the independent column reference's arithmetic.
                        const auto t = (edge - previous[axis]) / (current[axis] - previous[axis]);
                        crossing[1 - axis] += t * (current[1 - axis] - previous[1 - axis]);
                    }
                    output.push_back(crossing);
                }
                if (current_inside)
                    output.push_back(current);
                previous = current;
                previous_inside = current_inside;
            }
            clipped = std::move(output);
        }
    }
    return clipped;
}
} // namespace chipcae::mesh::copper_detail
