#pragma once
#include "chipcae/mesh/screen_layer_resolution/v1.hpp"

#include <cmath>
#include <limits>
namespace chipcae::mesh::screen_layer_resolution::v1::detail {
// Validate before any indexing or allocation derived from caller-owned Mesh records.
inline bool valid_mesh(const Mesh& m) {
    if (m.layers.empty() || m.cells == 0 || m.cells > std::numeric_limits<std::size_t>::max() / 6)
        return false;
    if (m.input.contact != "none" || m.input.layers.size() != m.layers.size())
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
    for (std::size_t n = 0; n < m.layers.size(); ++n) {
        const auto& l = m.layers[n];
        const auto& input = m.input.layers[n];
        if (l.id != input.id || l.material != input.material || !std::isfinite(input.thickness) ||
            input.thickness <= 0 || l.z_hi != z + input.thickness || !std::isfinite(input.dx) ||
            input.dx <= 0 || !std::isfinite(input.dy) || input.dy <= 0)
            return false;
        if (!axis(l.x_edges, l.nx, m.input.width) || !axis(l.y_edges, l.ny, m.input.height) ||
            l.offset != offset || l.nx > (m.cells - offset) / l.ny || !std::isfinite(l.z_hi) ||
            l.z_lo != z || l.z_hi <= l.z_lo)
            return false;
        auto matches = [](const auto& edges, double step, double extent) {
            long double count = std::ceil(static_cast<long double>(extent) / step);
            if (count > 1 && static_cast<double>(count - 1) * step >= extent)
                --count;
            if (count != static_cast<long double>(edges.size() - 1))
                return false;
            for (std::size_t i = 1; i + 1 < edges.size(); ++i)
                if (edges[i] != static_cast<double>(i) * step)
                    return false;
            return true;
        };
        if (!matches(l.x_edges, input.dx, m.input.width) ||
            !matches(l.y_edges, input.dy, m.input.height))
            return false;
        offset += l.nx * l.ny;
        z = l.z_hi;
    }
    return offset == m.cells;
}
} // namespace chipcae::mesh::screen_layer_resolution::v1::detail
