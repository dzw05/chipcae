#include "chipcae/mesh/screen_layer_resolution/v1.hpp"
#include "mesh_validation.hpp"

#include <algorithm>
#include <tuple>
namespace chipcae::mesh::screen_layer_resolution::v1 {
namespace {
struct Overlap {
    std::size_t a, b;
    double lo, hi;
};
std::vector<Overlap> overlaps(const std::vector<double>& a, const std::vector<double>& b) {
    std::vector<Overlap> out;
    std::size_t i = 0, j = 0;
    while (i + 1 < a.size() && j + 1 < b.size()) {
        double lo = std::max(a[i], b[j]), hi = std::min(a[i + 1], b[j + 1]);
        if (hi > lo)
            out.push_back({i, j, lo, hi});
        if (a[i + 1] < b[j + 1])
            ++i;
        else if (b[j + 1] < a[i + 1])
            ++j;
        else {
            ++i;
            ++j;
        }
    }
    return out;
}
} // namespace
Expected<Interfaces> build_interfaces(const Mesh& m) {
    if (!detail::valid_mesh(m))
        return Error{"mesh", "invalid mesh dimensions, offsets or edges"};
    Interfaces out;
    out.by_parent.resize(m.cells);
    for (std::size_t n = 0; n + 1 < m.layers.size(); ++n) {
        const auto& a = m.layers[n];
        const auto& b = m.layers[n + 1];
        auto xs = overlaps(a.x_edges, b.x_edges), ys = overlaps(a.y_edges, b.y_edges);
        for (const auto& y : ys)
            for (const auto& x : xs) {
                Subface f;
                f.layer = n;
                f.lower = a.offset + y.a * a.nx + x.a;
                f.upper = b.offset + y.b * b.nx + x.b;
                f.lower_parent = f.lower;
                f.upper_parent = f.upper;
                f.rect = {x.lo, y.lo, x.hi, y.hi};
                f.area = (x.hi - x.lo) * (y.hi - y.lo);
                f.center = {(x.lo + x.hi) / 2, (y.lo + y.hi) / 2, a.z_hi};
                f.normal = {0, 0, 1};
                out.faces.push_back(f);
            }
    }
    std::sort(out.faces.begin(), out.faces.end(), [](const auto& a, const auto& b) {
        return std::tie(a.layer, a.lower, a.upper) < std::tie(b.layer, b.lower, b.upper);
    });
    for (std::size_t n = 0; n < out.faces.size(); ++n) {
        const auto& f = out.faces[n];
        if (f.lower >= m.cells || f.upper >= m.cells)
            return Error{"interfaces", "invalid cell"};
        out.by_parent[f.lower].push_back(n);
        out.by_parent[f.upper].push_back(n);
    }
    return out;
}
} // namespace chipcae::mesh::screen_layer_resolution::v1
