#include <algorithm>
#include <chipcae/mesh/screen_local_refine/v1.hpp>
#include <cmath>
#include <map>
namespace chipcae::mesh::screen_local_refine {
TransitionsV1 build_transitions(const PatchMeshV1& m) {
    TransitionsV1 out;
    if (!m.ok)
        return out;
    out.adjacency.resize(m.cells.size());
    using Sides = std::array<std::vector<std::size_t>, 2>;
    for (std::size_t d = 0; d < 3; ++d) {
        std::map<double, Sides> planes;
        for (std::size_t c = 0; c < m.cells.size(); ++c) {
            planes[m.cells[c].box.lo[d]][0].push_back(c);
            planes[m.cells[c].box.hi[d]][1].push_back(c);
        }
        const auto u = (d + 1) % 3, v = (d + 2) % 3;
        for (auto& [x, sides] : planes) {
            (void)x;
            // The inner side is sorted by lo[u] so its scan stops at the first cell past
            // a.hi[u]. The outer side is sorted only to keep face order deterministic;
            // its order does not bound the scan.
            auto order = [&](std::size_t a, std::size_t b) {
                return m.cells[a].box.lo[u] < m.cells[b].box.lo[u];
            };
            std::sort(sides[0].begin(), sides[0].end(), order);
            std::sort(sides[1].begin(), sides[1].end(), order);
            for (auto l : sides[1])
                for (auto r : sides[0]) {
                    if (l == r)
                        continue;
                    const auto& a = m.cells[l].box;
                    const auto& b = m.cells[r].box;
                    if (b.lo[u] >= a.hi[u])
                        break;
                    if (b.hi[u] <= a.lo[u])
                        continue;
                    if (std::min(a.hi[v], b.hi[v]) <= std::max(a.lo[v], b.lo[v]))
                        continue;
                    // The intersection is geometrically positive. An unrepresentable
                    // area is an error, never a missing adjacency or an infinite face.
                    double area = (std::min(a.hi[u], b.hi[u]) - std::max(a.lo[u], b.lo[u])) *
                                  (std::min(a.hi[v], b.hi[v]) - std::max(a.lo[v], b.lo[v]));
                    if (!std::isfinite(area) || area <= 0)
                        return {};
                    Face f{l, r, m.cells[l].local, m.cells[r].local, area, {}};
                    f.normal[d] = 1;
                    out.adjacency[l].push_back(out.faces.size());
                    out.adjacency[r].push_back(out.faces.size());
                    out.faces.push_back(f);
                }
        }
    }
    out.ok = true;
    return out;
}
} // namespace chipcae::mesh::screen_local_refine
