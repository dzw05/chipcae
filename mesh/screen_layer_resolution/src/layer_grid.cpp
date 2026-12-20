#include "chipcae/mesh/screen_layer_resolution/v1.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
namespace chipcae::mesh::screen_layer_resolution::v1 {
Expected<Mesh> build_layers(const Input& in) {
    auto bad = [](std::string p) {
        return Error{std::move(p), "invalid or unrepresentable input"};
    };
    auto positive = [](double x) { return std::isfinite(x) && x > 0; };
    if (!positive(in.width))
        return bad("width");
    if (!positive(in.height))
        return bad("height");
    if (in.layers.empty())
        return bad("layers");
    if (in.materials.empty())
        return bad("materials");
    if (in.contact != "none")
        return bad("contact");
    std::set<std::string> materials, ids;
    for (std::size_t n = 0; n < in.materials.size(); ++n) {
        const auto& a = in.materials[n];
        auto p = "materials[" + std::to_string(n) + "]";
        if (a.id.empty() || !materials.insert(a.id).second)
            return bad(p + ".id");
        for (std::size_t d = 0; d < 3; ++d)
            if (!positive(a.k[d]))
                return bad(p + ".k[" + std::to_string(d) + "]");
    }
    Mesh m;
    m.input = in;
    std::sort(m.input.materials.begin(), m.input.materials.end(), [](const auto& a, const auto& b) {
        return a.id < b.id;
    });
    double z = 0;
    // Validate the complete stack before allocating any axes.
    for (std::size_t n = 0; n < in.layers.size(); ++n) {
        const auto& a = in.layers[n];
        auto p = "layers[" + std::to_string(n) + "]";
        if (a.id.empty() || !ids.insert(a.id).second)
            return bad(p + ".id");
        if (!materials.contains(a.material))
            return bad(p + ".material");
        if (!positive(a.thickness) || !std::isfinite(z + a.thickness) || z + a.thickness <= z)
            return bad(p + ".thickness");
        if (!positive(a.dx))
            return bad(p + ".dx");
        if (!positive(a.dy))
            return bad(p + ".dy");
        long double nx = std::ceil(static_cast<long double>(in.width) / a.dx),
                    ny = std::ceil(static_cast<long double>(in.height) / a.dy);
        const auto limit = std::numeric_limits<std::size_t>::max() / sizeof(double);
        if (nx < 1 || ny < 1 || nx >= limit || ny >= limit || nx * ny >= limit ||
            nx * ny + static_cast<long double>(m.cells) >= limit)
            return bad(p + ".count");
        // Use the same rounded coordinates as edge generation.
        if (nx > 1 && static_cast<double>(nx - 1) * a.dx >= in.width)
            --nx;
        if (ny > 1 && static_cast<double>(ny - 1) * a.dy >= in.height)
            --ny;
        if (!positive(std::min(in.width, a.dx) * std::min(in.height, a.dy) * a.thickness))
            return bad(p + ".volume");
        LayerGrid l;
        l.id = a.id;
        l.material = a.material;
        l.nx = static_cast<std::size_t>(nx);
        l.ny = static_cast<std::size_t>(ny);
        l.offset = m.cells;
        l.z_lo = z;
        l.z_hi = z + a.thickness;
        m.cells += l.nx * l.ny;
        z = l.z_hi;
        m.layers.push_back(std::move(l));
    }
    try {
        for (std::size_t n = 0; n < m.layers.size(); ++n) {
            auto& l = m.layers[n];
            const auto& a = in.layers[n];
            l.x_edges.resize(l.nx + 1);
            l.y_edges.resize(l.ny + 1);
            for (std::size_t i = 0; i <= l.nx; ++i)
                l.x_edges[i] = i == l.nx ? in.width : static_cast<double>(i) * a.dx;
            for (std::size_t j = 0; j <= l.ny; ++j)
                l.y_edges[j] = j == l.ny ? in.height : static_cast<double>(j) * a.dy;
            for (std::size_t j = 0; j < l.ny; ++j)
                for (std::size_t i = 0; i < l.nx; ++i)
                    if (!positive((l.x_edges[i + 1] - l.x_edges[i]) *
                                  (l.y_edges[j + 1] - l.y_edges[j]) * a.thickness))
                        return bad("layers[" + std::to_string(n) + "].volume");
        }
    } catch (const std::bad_alloc&) {
        return bad("layers.count");
    }
    return m;
}
Expected<std::size_t> local_index(const LayerGrid& l, std::size_t i, std::size_t j) {
    if (i >= l.nx || j >= l.ny || l.nx == 0 ||
        j > (std::numeric_limits<std::size_t>::max() - i) / l.nx)
        return Error{"index", "out of range"};
    return j * l.nx + i;
}
Expected<std::size_t> adapt_index(
    std::size_t i, std::size_t j, std::size_t k, std::size_t nx, std::size_t ny, std::size_t nz) {
    LayerGrid l;
    l.nx = nx;
    l.ny = ny;
    auto v = local_index(l, i, j);
    if (auto* e = std::get_if<Error>(&v))
        return *e;
    auto a = std::get<std::size_t>(v);
    if (k >= nz || nz == 0 || a > (std::numeric_limits<std::size_t>::max() - k) / nz)
        return Error{"index", "out of range"};
    return a * nz + k;
}
} // namespace chipcae::mesh::screen_layer_resolution::v1
