#include "chipcae/solvers/struct_thermal/trace_adapter.hpp"

#include "chipcae/mesh/background/trace_mapping.hpp"
#include "detail.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace chipcae::mesh::screen_real_trace {
using namespace detail;
namespace {
trace::Column column(const ConnectionV1& c, const ConnectionV1::Rings& rings, double dbu_m) {
    const std::map<std::string, trace::Feature> features{{"via", trace::Feature::via},
                                                         {"tsv", trace::Feature::tsv},
                                                         {"ball", trace::Feature::ball},
                                                         {"bump", trace::Feature::bump}};
    PolysetLayer section{c.id, {0}, {}};
    // Match the importer's two lattices. Reconstruct the source coordinate
    // from the integer DBU to reject ambiguous off-lattice geometry.
    const double scale = 1e-6 / dbu_m;
    for (const auto& ring : rings) {
        for (const auto& point : ring)
            for (double um : point) {
                double tick = std::round(um * scale);
                if (!std::isfinite(tick) || std::abs(tick) > 9007199254740991.0 ||
                    tick / scale != um)
                    invalid("connections/" + c.id, "coordinate outside polyset lattice");
                section.coordinates.push_back(static_cast<std::int64_t>(tick));
            }
        section.ring_offsets.push_back(static_cast<std::int64_t>(section.coordinates.size() / 2));
    }
    return {features.at(c.feature), c.first, c.last, c.metal, std::move(section)};
}
} // namespace

static Expected<ProjectionV1>
map_projection_impl(const ManifestV1& m, const PreparedInputV1& inputs, bool native_order) try {
    if (!m.missing.empty())
        invalid("originals", "incomplete mapping input");
    std::vector<trace::Column> columns;
    for (const auto& c : m.connections)
        if (const auto* rings = std::get_if<ConnectionV1::Rings>(&c.section))
            columns.push_back(column(c, *rings, inputs.polyset.dbu_m));
    const auto& [x, y, z] = m.axes_m;
    auto kind = m.representation == "diag3" ? trace::Kind::diag3 : trace::Kind::scalar;
    auto mapped = trace::map_traces_attributed(inputs.stack,
                                               inputs.polyset,
                                               columns,
                                               m.conductivity,
                                               trace::Grid{x, y, z},
                                               kind,
                                               m.raw_layout,
                                               inputs.attribution);
    if (!mapped)
        return mapped.error();
    auto& attributed = mapped.value();
    auto& native = attributed.mapping;
    if (native.raw_sha256 != m.inventory.at("originals").at(0).at("sha256").as<std::string>())
        integrity("mapper", "layout digest mismatch");
    if (native_order) {
        auto problem = solvers::struct_thermal::mapped_problem(native);
        if (!problem)
            return problem.error();
        const auto& consumed = problem.value();
        const auto& grid = native.projection.grid;
        if (consumed.x != grid.x || consumed.y != grid.y || consumed.z != grid.z ||
            consumed.material != native.projection.material ||
            consumed.direction != native.projection.direction)
            integrity("thermal", "native Mapping consumption mismatch");
    }
    ProjectionV1 out;
    std::ostringstream csv;
    auto written = trace::write_attribution_csv(csv, inputs.attribution, attributed);
    if (!written)
        return written.error();
    out.attribution_csv = csv.str();
    out.attribution_counts = object({{"holes", attributed.holes.size()},
                                     {"one_to_many", attributed.one_to_many},
                                     {"duplicated_holes", attributed.duplicated_holes},
                                     {"unassigned_holes", attributed.unassigned_holes},
                                     {"repeated_ids", attributed.repeated_ids},
                                     {"repeated_ring_owners", attributed.repeated_ring_owners},
                                     {"shared_m3", attributed.shared_m3},
                                     {"unowned_m3", attributed.unowned_m3}});
    out.native_order = native_order;
    out.mapper = object({{"version", "trace-mapping/1"},
                         {"algorithm", "sha256"},
                         {"raw_sha256", native.raw_sha256},
                         {"layout_signature", native.layout_signature},
                         {"material_signature", native.material_signature},
                         {"projection_signature", native.projection_signature},
                         {"signature", native.signature},
                         {"direction_count", native.direction_count}});
    out.risks = inputs.warnings;
    if (native_order)
        out.risks.emplace_back("thermal mapped_problem consumed native Mapping");
    auto& p = native.projection;
    if (!native.direction_warning().empty())
        out.risks.emplace_back(native.direction_warning());
    if (std::find(p.unconfirmed.begin(), p.unconfirmed.end(), 1) != p.unconfirmed.end())
        out.risks.emplace_back("未确认");

    if (native.layer_volume.size() != m.layers.size() || native.materials.empty())
        integrity("mapper", "invalid volume or material table");
    for (double v : native.layer_volume)
        if (!std::isfinite(v) || v < 0)
            integrity("mapper", "invalid layer volume");
    for (const auto& k : native.materials)
        for (double value : k)
            if (!std::isfinite(value) || !(value > 0))
                integrity("mapper", "invalid conductivity");
    out.materials = std::move(native.materials);
    out.layer_volume_m3 = std::move(native.layer_volume);

    // Only one array of scratch space is live. Copy contiguous z columns
    // from native (i*ny+j)*nz to I25 (j*nx+i)*nz for every per-cell field.
    auto reorder = [&]<typename T>(std::vector<T>& values) {
        if (values.size() != m.cells)
            integrity("mapper", "cell count mismatch");
        if (native_order)
            return std::move(values);
        const auto nx = x.size() - 1, ny = y.size() - 1, nz = z.size() - 1;
        std::vector<T> result(m.cells);
        for (std::size_t j = 0; j < ny; ++j)
            for (std::size_t i = 0; i < nx; ++i)
                std::copy_n(
                    values.data() + (i * ny + j) * nz, nz, result.data() + (j * nx + i) * nz);
        std::vector<T>().swap(values);
        return result;
    };
    out.material = reorder(p.material);
    out.fraction = reorder(p.fraction);
    out.vertical_fraction = reorder(p.vertical_fraction);
    out.through = reorder(p.through);
    out.direction = reorder(p.direction);
    out.unconfirmed = reorder(p.unconfirmed);
    for (std::size_t i = 0; i < m.cells; ++i)
        if (out.material[i] >= out.materials.size() ||
            !(0 <= out.vertical_fraction[i] && out.vertical_fraction[i] <= out.fraction[i] &&
              out.fraction[i] <= 1) ||
            out.through[i] > 7 || out.direction[i] > 1 || out.unconfirmed[i] > 1)
            integrity("mapper", "invalid projected cell " + std::to_string(i));
    return out;
} catch (const Error& e) {
    return e;
} catch (const std::exception& e) {
    return Error{"trace_mapping", std::string("INPUT_INVALID ") + e.what()};
}
Expected<ProjectionV1> map_projection(const ManifestV1& m, const PreparedInputV1& inputs) {
    return map_projection_impl(m, inputs, false);
}
Expected<ProjectionV1> map_native_projection(const ManifestV1& m, const PreparedInputV1& inputs) {
    return map_projection_impl(m, inputs, true);
}
} // namespace chipcae::mesh::screen_real_trace
