#include "cutcell_apply_profile.hpp"

#include <algorithm>
#include <cmath>

namespace chipcae::adapt::cutcell::detail {
ApplyProfile& apply_profile() {
    static ApplyProfile profile;
    return profile;
}
bool regular_hexahedron(const Mesh& mesh, std::size_t cell) {
    const auto& c = mesh.cells.at(cell);
    if (c.pieces.size() != 1 || c.vertices.size() != 8 || c.faces.size() != 6 ||
        std::abs(c.volume / c.background_volume - 1) > 1e-12)
        return false;
    Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
    for (const auto v : c.vertices)
        for (std::size_t d = 0; d < 3; ++d) {
            lo[d] = std::min(lo[d], mesh.vertices[v][d]);
            hi[d] = std::max(hi[d], mesh.vertices[v][d]);
        }
    const auto width = hi - lo;
    if (*std::min_element(width.begin(), width.end()) <= 0 ||
        std::abs(volume({lo, hi}) / c.volume - 1) > 1e-12)
        return false;
    unsigned corners = 0;
    for (const auto v : c.vertices) {
        unsigned mask = 0;
        for (std::size_t d = 0; d < 3; ++d) {
            const auto x = (mesh.vertices[v][d] - lo[d]) / width[d];
            if (std::abs(x) <= 1e-12)
                continue;
            if (std::abs(x - 1) > 1e-12)
                return false;
            mask |= 1U << d;
        }
        if (corners & (1U << mask))
            return false;
        corners |= 1U << mask;
    }
    for (const auto ref : c.faces) {
        const auto& f = mesh.faces[ref.face];
        if (f.vertices.size() != 4)
            return false;
        double largest = 0;
        for (double value : f.normal)
            largest = std::max(largest, std::abs(value));
        if (std::abs(largest - 1) > 1e-12)
            return false;
    }
    return corners == 255U;
}
} // namespace chipcae::adapt::cutcell::detail
