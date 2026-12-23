#include "chipcae/solvers/struct_thermal/trace_adapter.hpp"
#include "model.hpp"

#include <algorithm>
#include <stdexcept>

namespace gap {
Field map_baseline(const Fixture& c, Diagnostics& d) {
    namespace mesh = chipcae::mesh;
    namespace trace = mesh::trace;
    mesh::StackModel stack;
    mesh::Polyset poly{c.dbu, {}};
    for (const auto& layer : c.layers) {
        auto& l = stack.layers.emplace_back();
        l.name = "layer_" + std::to_string(stack.layers.size());
        l.thickness = layer.thickness * c.dbu;
        l.material = "base";
        l.copper = mesh::CopperSpec{"cu", {}, mesh::CopperPolygons{"", l.name}};
        mesh::PolysetLayer section{l.name, {0}, {}};
        for (const auto& ring : layer.polygons) {
            for (auto pt : ring)
                section.coordinates.insert(section.coordinates.end(), pt.begin(), pt.end());
            section.ring_offsets.push_back(
                static_cast<std::int64_t>(section.coordinates.size() / 2));
        }
        poly.layers.push_back(std::move(section));
    }
    auto g = make_grid(c, c.coarse);
    const trace::Grid grid{g.metres(0, c.dbu), g.metres(1, c.dbu), g.metres(2, c.dbu)};
    auto mapped = trace::map_traces(
        stack, poly, {}, {{"base", c.base}, {"cu", c.cu}}, grid, trace::Kind::diag3, c.raw);
    if (!mapped)
        throw std::runtime_error(mapped.error().reason);
    const auto& m = mapped.value();
    auto problem = st::mapped_problem(m);
    if (!problem)
        throw std::runtime_error(problem.error().reason);
    d.raw_sha256 = m.raw_sha256;
    d.signature = m.signature;
    d.layout = m.layout_signature;
    d.projection = m.projection_signature;
    d.material = m.material_signature;
    d.direction_count = m.direction_count;
    d.warning = m.direction_warning();
    const auto& p = m.projection;
    const auto [nx, ny, nz] = g.shape();
    for (int j = 0; j < ny; ++j)
        for (int k = 0; k < nz; ++k) {
            bool through = true;
            for (int i = 0; i < nx; ++i) {
                const auto id = g.id({i, j, k});
                d.copper += p.fraction[id] * c.coarse[0] * c.coarse[1] * c.coarse[2];
                through &= (p.through[id] & 1) != 0;
                const int interface = c.layers.front().thickness;
                if (g.faces[2][k] < interface && interface < g.faces[2][k + 1]) {
                    d.max_vertical = std::max(d.max_vertical, p.vertical_fraction[id]);
                    d.interface_bits |= p.through[id];
                }
            }
            if (c.normal == 0)
                d.channel |= through;
        }
    if (c.normal == 2)
        d.channel = (d.interface_bits & 4) != 0;
    auto& q = problem.value();
    return {std::move(g), std::move(q.materials), std::move(q.material), std::move(q.direction)};
}
} // namespace gap
