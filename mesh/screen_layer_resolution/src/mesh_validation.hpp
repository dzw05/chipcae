#pragma once
#include "chipcae/mesh/screen_layer_resolution/v1.hpp"

#include <cmath>
#include <limits>
namespace chipcae::mesh::screen_layer_resolution::v1::detail {
// Validate before any indexing or allocation derived from caller-owned Mesh records.
inline bool valid_mesh(const Mesh& m) {
    if (m.layers.empty() || m.cells == 0 || m.cells > std::numeric_limits<std::size_t>::max() / 6)
        return false;
    std::size_t offset = 0;
    double z = 0;
    auto axis = [](const std::vector<double>& edges, std::size_t count, double extent) {
        if (count == 0 || count == std::numeric_limits<std::size_t>::max() ||
            edges.size() != count + 1 || !std::isfinite(extent) || extent <= 0 ||
            edges.front() != 0 || edges.back() != extent)
            return false;
        for (std::size_t i = 1; i < edges.size(); ++i)
            if (!std::isfinite(edges[i]) || edges[i] <= edges[i - 1])
                return false;
        return true;
    };
    for (const auto& l : m.layers) {
        if (!axis(l.x_edges, l.nx, m.input.width) || !axis(l.y_edges, l.ny, m.input.height) ||
            l.offset != offset || l.nx > (m.cells - offset) / l.ny || !std::isfinite(l.z_hi) ||
            l.z_lo != z || l.z_hi <= l.z_lo)
            return false;
        offset += l.nx * l.ny;
        z = l.z_hi;
    }
    return offset == m.cells;
}
} // namespace chipcae::mesh::screen_layer_resolution::v1::detail
