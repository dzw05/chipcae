#include "boundary.hpp"
#include "chipcae/solvers/struct_thermal/thermal.hpp"
#include "limits.hpp"
#include "surface.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <jsoncons/json.hpp>
#include <limits>
#include <numeric>
#include <ostream>
#include <set>

namespace chipcae::solvers::struct_thermal {
mesh::Expected<Problem> assembly_problem(const Problem& input, std::string_view text) {
    try {
        auto boxes = jsoncons::json::parse(text);
        if (!boxes.is_array())
            return mesh::Error{"assembly", "expected array"};
        // Each box is checked against every cell; bound the array by the existing source limit.
        if (boxes.size() > detail::max_sources)
            return mesh::Error{"assembly", "too many boxes"};
        Problem p = input;
        if (!detail::valid_axis(p.x) || !detail::valid_axis(p.y) || !detail::valid_axis(p.z) ||
            !detail::matches_cell_count(
                p.x.size() - 1, p.y.size() - 1, p.z.size() - 1, p.material.size()))
            return mesh::Error{"assembly", "invalid grid"};
        std::set<std::string> names;
        for (const auto& box : boxes.array_range()) {
            auto name = box.at("name").as<std::string>();
            if (name.empty() || !names.insert(name).second)
                return mesh::Error{"assembly", "duplicate or empty name"};
            const auto& raw_id = box.at("material_id");
            if (!raw_id.is_uint64() || raw_id.as<std::uint64_t>() >= p.materials.size() ||
                raw_id.as<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max())
                return mesh::Error{"assembly", "unknown material"};
            const auto id = raw_id.as<std::uint32_t>();
            Triple lo{}, hi{};
            if (box.at("lo").size() != 3 || box.at("hi").size() != 3)
                return mesh::Error{"assembly", "expected xyz boxes"};
            for (int d = 0; d < 3; ++d) {
                lo[d] = box.at("lo")[d].as<double>();
                hi[d] = box.at("hi")[d].as<double>();
                if (!(std::isfinite(lo[d]) && std::isfinite(hi[d]) && lo[d] < hi[d]))
                    return mesh::Error{"assembly", "invalid box"};
            }
            for (std::size_t i = 0; i + 1 < p.x.size(); ++i)
                for (std::size_t j = 0; j + 1 < p.y.size(); ++j)
                    for (std::size_t k = 0; k + 1 < p.z.size(); ++k) {
                        Triple c{std::midpoint(p.x[i], p.x[i + 1]),
                                 std::midpoint(p.y[j], p.y[j + 1]),
                                 std::midpoint(p.z[k], p.z[k + 1])};
                        bool inside = true;
                        for (int d = 0; d < 3; ++d)
                            inside = inside && c[d] >= lo[d] && c[d] < hi[d];
                        if (inside)
                            p.material[(i * (p.y.size() - 1) + j) * (p.z.size() - 1) + k] = id;
                    }
        }
        return p;
    } catch (const std::exception&) {
        return mesh::Error{"assembly", "invalid assembly JSON"};
    }
}

static bool valid_export_boundaries(const Problem& p) {
    if (p.boundaries.empty() && p.surface_sources.empty())
        return !detail::validate_faces(detail::legacy_faces(p));
    return !detail::validate_boundaries(p);
}

void write_audit_json(std::ostream& out, const Problem& p, const Result& r) {
    if (!detail::valid_axis(p.x) || !detail::valid_axis(p.y) || !detail::valid_axis(p.z) ||
        !detail::matches_cell_count(
            p.x.size() - 1, p.y.size() - 1, p.z.size() - 1, r.rise.size()) ||
        p.material.size() != r.rise.size() ||
        !std::all_of(r.balance.side_W.begin(),
                     r.balance.side_W.end(),
                     [](double q) { return std::isfinite(q); }) ||
        !valid_export_boundaries(p)) {
        out.setstate(std::ios::failbit);
        return;
    }
    using J = jsoncons::json;
    J d;
    d["axis_order"] = J::parse(R"(["x","y","z"])");
    d["axes"]["x"] = p.x;
    d["axes"]["y"] = p.y;
    d["axes"]["z"] = p.z;
    d["cv_id_formula"] = "(i*ny+j)*nz+k";
    d["coordinate_unit"] = "m";
    d["validation_profile"] =
        p.boundaries.empty() ? "synthetic_bottom_dirichlet" : "synthetic_explicit_boundaries";
    d["materials_W_mK"] = J::array();
    for (auto m : p.materials) {
        if (m.tensor == Tensor::scalar)
            m.k.fill(m.k[0]);
        d["materials_W_mK"].push_back(m.k);
    }
    for (const auto* key : {"temperature_K", "material_ids", "cv_id"}) {
        J values = J::array();
        for (std::size_t i = 0; i + 1 < p.x.size(); ++i) {
            J row = J::array();
            for (std::size_t j = 0; j + 1 < p.y.size(); ++j) {
                J line = J::array();
                for (std::size_t k = 0; k + 1 < p.z.size(); ++k) {
                    auto c = (i * (p.y.size() - 1) + j) * (p.z.size() - 1) + k;
                    line.push_back(std::string_view(key) == "temperature_K"
                                       ? r.reference_K + r.rise.at(c)
                                   : std::string_view(key) == "cv_id" ? double(c)
                                                                      : double(p.material.at(c)));
                }
                row.push_back(line);
            }
            values.push_back(row);
        }
        d[key] = values;
    }
    const char* names[] = {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"};
    for (int side = 0; side < 6; ++side) {
        Boundary b;
        if (p.boundaries.empty())
            b = side == 4   ? Boundary{BoundaryKind::fixed, p.bottom_K, 0}
                : side == 5 ? Boundary{BoundaryKind::convective, p.ambient_K, p.h}
                            : Boundary{BoundaryKind::adiabatic, 0, 0};
        else
            b = p.boundaries.at(side);
        J bc;
        bc["type"] = b.kind == BoundaryKind::fixed        ? "dirichlet"
                     : b.kind == BoundaryKind::convective ? "convection"
                                                          : "adiabatic";
        if (b.kind == BoundaryKind::fixed)
            bc["temperature_K"] = b.temperature_K;
        if (b.kind == BoundaryKind::convective) {
            bc["ambient_K"] = b.temperature_K;
            bc["h_W_m2K"] = b.h;
        }
        d["boundary"][names[side]] = bc;
        d["side_outward_W"][names[side]] = r.balance.side_W[side];
    }
    d["sources"] = J::array();
    auto source = [&](Triple lo, Triple hi, double watts, bool surface) {
        J s;
        s["lo_m"] = lo;
        s["hi_m"] = hi;
        s["watts"] = watts;
        if (surface)
            s["type"] = "silicon_bottom_surface";
        d["sources"].push_back(s);
    };
    for (auto s : p.sources)
        source(s.lo, s.hi, s.watts, false);
    for (auto s : p.surface_sources) {
        auto volume = detail::surface_volume(p, s);
        if (!volume) {
            out.setstate(std::ios::failbit);
            return;
        }
        source(volume.value().lo, volume.value().hi, s.watts, true);
    }
    d["injected_W"] = r.balance.injected_W;
    d["true_relative_residual"] = r.true_relative_residual;
    const auto peak = std::size_t(std::max_element(r.rise.begin(), r.rise.end()) - r.rise.begin());
    const auto nz = p.z.size() - 1, ny = p.y.size() - 1;
    const std::array<std::size_t, 3> index{peak / (ny * nz), peak / nz % ny, peak % nz};
    d["receipt"]["temperature_K"] = r.reference_K + r.rise.at(peak);
    d["receipt"]["index_xyz"] = index;
    d["receipt"]["xyz_m"] = Triple{std::midpoint(p.x[index[0]], p.x[index[0] + 1]),
                                   std::midpoint(p.y[index[1]], p.y[index[1] + 1]),
                                   std::midpoint(p.z[index[2]], p.z[index[2] + 1])};
    out << pretty_print(d);
}
void write_field(std::ostream& out, const Problem& p, const Result& r) {
    if (!detail::valid_axis(p.x) || !detail::valid_axis(p.y) || !detail::valid_axis(p.z) ||
        !detail::matches_cell_count(
            p.x.size() - 1, p.y.size() - 1, p.z.size() - 1, r.rise.size()) ||
        p.material.size() != r.rise.size() ||
        !std::all_of(r.balance.side_W.begin(),
                     r.balance.side_W.end(),
                     [](double q) { return std::isfinite(q); }) ||
        !valid_export_boundaries(p)) {
        out.setstate(std::ios::failbit);
        return;
    }
    out << std::setprecision(17)
        << "# axes=x,y,z; order=C; cv_id=(i*ny+j)*nz+k; coordinates=m; temperature=K\n";
    out << "cv_id,i,j,k,x_m,y_m,z_m,temperature_K\n";
    std::size_t c = 0;
    for (std::size_t i = 0; i + 1 < p.x.size(); ++i)
        for (std::size_t j = 0; j + 1 < p.y.size(); ++j)
            for (std::size_t k = 0; k + 1 < p.z.size(); ++k, ++c)
                out << c << ',' << i << ',' << j << ',' << k << ','
                    << std::midpoint(p.x[i], p.x[i + 1]) << ',' << std::midpoint(p.y[j], p.y[j + 1])
                    << ',' << std::midpoint(p.z[k], p.z[k + 1]) << ','
                    << r.reference_K + r.rise.at(c) << '\n';
    out << "# outward_side_W=-x,+x,-y,+y,-z,+z\n#";
    for (double q : r.balance.side_W)
        out << ' ' << q;
    out << "\n# input_W=" << r.balance.input_W << " injected_W=" << r.balance.injected_W << '\n';
}
} // namespace chipcae::solvers::struct_thermal
