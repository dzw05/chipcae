#pragma once
#include "chipcae/io/vtkhdf_results.hpp"
#include "chipcae/solve/case_loader.hpp"
#include "chipcae/solve/mixture.hpp"
#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "copper_guard.hpp"
#include "footprint_area.hpp"
#include "product_copper.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <span>

namespace chipcae::solve::product {
namespace pf = solvers::fem::product;
inline pf::Problem problem(const RunInputs& inputs,
                           const mesh::HexMeshArrays& arrays,
                           const mesh::cut::CutLayerArrays* cut,
                           const solvers::fvm::FvGrid& grid) {
    pf::Problem p;
    p.preconditioner = inputs.linear.preconditioner;
    if (inputs.linear.rtol_present)
        p.rtol = inputs.linear.rtol;
    if (inputs.linear.max_iter_present)
        p.max_iter = inputs.linear.max_iter;
    p.reference_temperature = inputs.T_ref;
    // The current material carrier has no rho/cp. Unit volumetric capacity is
    // explicit for steady temperature transfer; it cancels within every CV.
    p.heat_capacity.assign(grid.cv_volume.size(), 1);
    const auto nz = arrays.axes[2].empty() ? 0 : arrays.axes[2].size() - 1;
    const auto nx = arrays.axes[0].empty() ? 0 : arrays.axes[0].size() - 1;
    const auto ny = arrays.axes[1].empty() ? 0 : arrays.axes[1].size() - 1;
    const auto columns = nx * ny;
    const auto copper_layers = static_cast<std::size_t>(std::count_if(
        inputs.stack.layers.begin(), inputs.stack.layers.end(), [](const auto& layer) {
            return layer.copper.has_value();
        }));
    if (nz == 0 || columns == 0 ||
        ((!arrays.copper_layer_of_layer.empty() || copper_layers != 0) &&
         arrays.copper_layer_of_layer.size() != inputs.stack.layers.size()) ||
        (!arrays.copper_phi.empty() && arrays.copper_phi.size() != copper_layers * columns))
        throw InputError(ErrorCode::INPUT_INVALID, "invalid copper map dimensions");
    for (double f : arrays.copper_phi)
        if (!std::isfinite(f) || f < 0 || f > 1)
            throw InputError(ErrorCode::INPUT_INVALID, "invalid copper fraction");
    std::map<Index, std::size_t> source;
    for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv)
        for (auto j = grid.constituent_off[cv]; j < grid.constituent_off[cv + 1]; ++j)
            if (!source.emplace(grid.constituent_gid[static_cast<std::size_t>(j)], cv).second)
                throw InputError(
                    ErrorCode::CUT_UNSUPPORTED,
                    "vem/input: multi-material parent requires a frozen prism export mapping");
    std::map<Index, std::size_t> polygons;
    if (cut) {
        if (!cut->polyhedra)
            throw InputError(ErrorCode::CUT_UNSUPPORTED,
                             "vem/input: production polyhedron export required");
        for (std::size_t i = 0; i < cut->polyhedra->parent_elem_gid.size(); ++i)
            if (!polygons.emplace(cut->polyhedra->parent_elem_gid[i], i).second)
                throw InputError(
                    ErrorCode::CUT_UNSUPPORTED,
                    "vem/input: disconnected parent requires a frozen prism aggregate export");
    }
    for (std::size_t e = 0; e < arrays.elem_gid.size(); ++e) {
        const auto gid = arrays.elem_gid[e];
        if (!source.contains(gid))
            continue; // M2 void, no thermal or mechanical material.
        const auto& attr =
            arrays.attr_table.entries.at(static_cast<std::size_t>(arrays.attribute[e] - 1));
        const auto name = std::find_if(arrays.attr_table.materials.begin(),
                                       arrays.attr_table.materials.end(),
                                       [&](const auto& v) { return v.second == attr.material; });
        if (name == arrays.attr_table.materials.end())
            throw InputError(ErrorCode::INPUT_INVALID, "vem/material: missing material ID");
        const auto& m = inputs.materials.at(name->first);
        const auto layer = std::find_if(inputs.stack.layers.begin(),
                                        inputs.stack.layers.end(),
                                        [&](const auto& l) { return l.name == attr.layer; });
        if (layer == inputs.stack.layers.end())
            throw InputError(ErrorCode::CUT_UNSUPPORTED,
                             "vem/material: isotropic layer material required");
        pf::Cell c;
        c.source_cv = source.at(gid);
        c.parent_elem_gid = gid;
        c.material = {m.E, m.nu, m.alpha};
        const auto layer_index = static_cast<std::size_t>(layer - inputs.stack.layers.begin());
        if (layer->copper)
            detail::require_planar_metal_copper(*layer);
        const auto copper =
            arrays.copper_layer_of_layer.empty() ? -1 : arrays.copper_layer_of_layer[layer_index];
        if (gid < 0 || (layer->copper && static_cast<std::size_t>(gid) / nz >= columns))
            throw InputError(ErrorCode::INPUT_INVALID, "invalid element gid for copper map");
        if ((layer->copper && (copper < 0 || static_cast<std::size_t>(copper) >= copper_layers)) ||
            (!layer->copper && copper != -1))
            throw InputError(ErrorCode::INPUT_INVALID, "invalid copper layer mapping");
        if (layer->copper) {
            const double f = product_copper_fraction(arrays, layer_index, gid, nz, columns);
            const auto mixed = mixture(m, inputs.materials.at(layer->copper->metal), f);
            c.material.C.emplace();
            for (std::size_t i = 0; i < 6; ++i)
                for (std::size_t j = 0; j < 6; ++j)
                    (*c.material.C)[6 * i + j] = mixed.C(static_cast<int>(i), static_cast<int>(j));
            for (std::size_t i = 0; i < 3; ++i)
                c.material.alpha3[i] = mixed.alpha[static_cast<int>(i)];
        }
        auto vertex = [&](std::size_t i) {
            const auto n = static_cast<std::size_t>(arrays.hex.at(8 * e + i));
            return pf::Point{
                arrays.vertices[3 * n], arrays.vertices[3 * n + 1], arrays.vertices[3 * n + 2]};
        };
        auto lo = vertex(0), hi = vertex(6);
        c.z0 = lo[2];
        c.z1 = hi[2];
        c.kind = pf::Kind::Hex27;
        c.eta = 1;
        c.footprint = {{lo[0], lo[1]}, {hi[0], lo[1]}, {hi[0], hi[1]}, {lo[0], hi[1]}};
        if (auto found = polygons.find(gid); found != polygons.end()) {
            const auto& poly = *cut->polyhedra;
            const auto i = found->second;
            std::vector<std::vector<pf::Point>> faces;
            std::set<pf::Point> vertices;
            for (auto f = poly.poly_off[i]; f < poly.poly_off[i + 1]; ++f) {
                const auto face =
                    static_cast<std::size_t>(poly.poly_faces[static_cast<std::size_t>(f)]);
                std::vector<pf::Point> ring;
                for (auto q = poly.face_off[face]; q < poly.face_off[face + 1]; ++q) {
                    const auto n =
                        static_cast<std::size_t>(poly.face_conn[static_cast<std::size_t>(q)]);
                    pf::Point point{
                        poly.points[3 * n], poly.points[3 * n + 1], poly.points[3 * n + 2]};
                    ring.push_back(point);
                    vertices.insert(point);
                }
                faces.push_back(std::move(ring));
            }
            if (vertices.empty())
                throw InputError(ErrorCode::CUT_UNSUPPORTED, "vem/input: empty cut prism");
            c.z0 = vertices.begin()->at(2);
            c.z1 = c.z0;
            for (auto x : vertices) {
                c.z0 = std::min(c.z0, x[2]);
                c.z1 = std::max(c.z1, x[2]);
            }
            c.footprint.clear();
            for (const auto& face : faces)
                if (std::all_of(
                        face.begin(), face.end(), [&](const auto& x) { return x[2] == c.z0; })) {
                    if (!c.footprint.empty())
                        throw InputError(
                            ErrorCode::CUT_UNSUPPORTED,
                            "vem/input: multiple bottom faces require aggregate export");
                    for (auto x : face)
                        c.footprint.push_back({x[0], x[1]});
                }
            if (c.footprint.size() < 3 || vertices.size() != 2 * c.footprint.size())
                throw InputError(ErrorCode::CUT_UNSUPPORTED,
                                 "vem/input: only extruded simple cut prisms are supported");
            for (auto x : c.footprint)
                if (!vertices.contains({x[0], x[1], c.z1}))
                    throw InputError(ErrorCode::CUT_UNSUPPORTED,
                                     "vem/input: oblique thickness cut is not a prism");
            double signed_sum = 0;
            for (std::size_t j = 0; j < c.footprint.size(); ++j) {
                auto a = c.footprint[j], b = c.footprint[(j + 1) % c.footprint.size()];
                signed_sum += a[0] * b[1] - a[1] * b[0];
            }
            if (signed_sum < 0)
                std::reverse(c.footprint.begin(), c.footprint.end());
            const auto h = std::max(hi[0] - lo[0], hi[1] - lo[1]);
            // Area is |shoelace sum|/2.  eta = area/(h h) so a square of side h
            // has eta = 1, the same assignment used for Hex27 cells.  Dividing
            // the raw sum by 2*h*h already equalled area/(h h); dividing the
            // true area by 2*h*h would halve eta and contradict eta = 1 on a
            // square.
            const double area = footprint_area(std::span<const std::array<double, 2>>{c.footprint});
            c.eta = regularity_eta(area, h);
            if (!(c.eta >= .01))
                throw InputError(
                    ErrorCode::CUT_UNSUPPORTED,
                    "vem/input: eta<1% requires M2 prism aggregation, unavailable on this tree");
            c.kind = inputs.vem_order == 1 ? pf::Kind::Prism1 : pf::Kind::Prism2;
        }
        p.cells.push_back(std::move(c));
    }
    if (p.cells.empty())
        throw InputError(ErrorCode::INPUT_INVALID, "vem/input: empty solid domain");
    pf::Point lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
    std::set<pf::Point> vertices;
    for (const auto& c : p.cells)
        for (auto z : {c.z0, c.z1})
            for (auto x : c.footprint) {
                pf::Point v{x[0], x[1], z};
                vertices.insert(v);
                for (std::size_t d = 0; d < 3; ++d) {
                    lo[d] = std::min(lo[d], v[d]);
                    hi[d] = std::max(hi[d], v[d]);
                }
            }
    if (inputs.fixed.empty()) {
        const auto a = *vertices.begin();
        auto b = a, c = a;
        double longest = 0, area = 0;
        for (auto x : vertices) {
            const auto length = std::hypot(x[0] - a[0], x[1] - a[1]);
            if (x[2] == a[2] && x[1] == a[1] && length > longest) {
                b = x;
                longest = length;
            }
        }
        for (auto x : vertices) {
            const auto cross =
                std::abs((b[0] - a[0]) * (x[1] - a[1]) - (b[1] - a[1]) * (x[0] - a[0]));
            if (x[2] == a[2] && cross > area) {
                c = x;
                area = cross;
            }
        }
        // b must lie on an x-directed edge for the frozen component 3-2-1.
        if (!(area > 0) || b[1] != a[1])
            throw InputError(ErrorCode::CUT_UNSUPPORTED,
                             "vem/constraints: use explicit fixed constraints for this footprint");
        p.essential = [a, b, c](const pf::Point& x, std::size_t d) -> std::optional<double> {
            if (x == a || (x == b && d != 0) || (x == c && d == 2))
                return 0;
            return std::nullopt;
        };
    } else {
        std::vector<std::pair<std::size_t, double>> planes;
        const std::map<std::string, std::pair<std::size_t, bool>> targets{{"face:xmin", {0, false}},
                                                                          {"face:xmax", {0, true}},
                                                                          {"face:ymin", {1, false}},
                                                                          {"face:ymax", {1, true}},
                                                                          {"face:zmin", {2, false}},
                                                                          {"face:zmax", {2, true}}};
        for (const auto& target : inputs.fixed) {
            auto it = targets.find(target);
            if (it == targets.end())
                throw InputError(ErrorCode::CUT_UNSUPPORTED,
                                 "vem/constraints: unsupported fixed target " + target);
            auto [d, upper] = it->second;
            planes.emplace_back(d, upper ? hi[d] : lo[d]);
        }
        p.essential = [planes](const pf::Point& x, std::size_t) -> std::optional<double> {
            for (auto [d, v] : planes)
                if (x[d] == v)
                    return 0;
            return std::nullopt;
        };
    }
    return p;
}
inline pf::Point solve_three(std::array<std::array<double, 3>, 3> matrix, pf::Point rhs) {
    constexpr double kRankTolerance = 1e-12;
    for (std::size_t k = 0; k < 3; ++k) {
        auto pivot = k;
        for (std::size_t i = k + 1; i < 3; ++i)
            if (std::abs(matrix[i][k]) > std::abs(matrix[pivot][k]))
                pivot = i;
        if (!(std::abs(matrix[pivot][k]) > kRankTolerance))
            throw InputError(ErrorCode::INTERNAL, "vem/output: singular normalized moment matrix");
        std::swap(matrix[k], matrix[pivot]);
        std::swap(rhs[k], rhs[pivot]);
        for (std::size_t i = k + 1; i < 3; ++i) {
            const auto factor = matrix[i][k] / matrix[k][k];
            for (std::size_t j = k; j < 3; ++j)
                matrix[i][j] -= factor * matrix[k][j];
            rhs[i] -= factor * rhs[k];
        }
    }
    pf::Point result{};
    for (std::size_t i = 3; i-- > 0;) {
        auto value = rhs[i];
        for (std::size_t j = i + 1; j < 3; ++j)
            value -= matrix[i][j] * result[j];
        result[i] = value / matrix[i][i];
    }
    return result;
}
inline std::vector<pf::Point> temperature_gradients(const pf::Result& r,
                                                    const solvers::fvm::FvGrid& grid,
                                                    const solvers::fvm::ThermalResult& thermal) {
    std::vector<pf::Point> scales(grid.cv_volume.size()), rhs(scales.size()),
        gradient(scales.size());
    std::vector<std::array<std::array<double, 3>, 3>> moments(scales.size());
    for (const auto& point : r.temperature_points)
        for (std::size_t d = 0; d < 3; ++d)
            scales[point.cv][d] = std::max(
                scales[point.cv][d], std::abs(point.position[d] - grid.cv_centroid[point.cv][d]));
    for (std::size_t q = 0; q < r.temperature.size(); ++q) {
        const auto& point = r.temperature_points[q];
        const auto cv = point.cv;
        pf::Point delta{};
        for (std::size_t d = 0; d < 3; ++d) {
            if (!(scales[cv][d] > 0))
                throw InputError(ErrorCode::INTERNAL,
                                 "vem/output: missing temperature transfer measure");
            delta[d] = (point.position[d] - grid.cv_centroid[cv][d]) / scales[cv][d];
        }
        // Normalize by heat content measure to avoid units in the rank check.
        const auto weight = point.capacity_weight / grid.cv_volume[cv];
        for (std::size_t a = 0; a < 3; ++a) {
            rhs[cv][a] += weight * delta[a] * (r.temperature[q] - thermal.T_cell[cv]);
            for (std::size_t b = 0; b < 3; ++b)
                moments[cv][a][b] += weight * delta[a] * delta[b];
        }
    }
    for (std::size_t cv = 0; cv < gradient.size(); ++cv) {
        gradient[cv] = solve_three(moments[cv], rhs[cv]);
        for (std::size_t d = 0; d < 3; ++d)
            gradient[cv][d] /= scales[cv][d];
    }
    return gradient;
}
inline std::pair<double, double> mechanical_qois(const pf::Problem& p, const pf::Result& r) {
    std::set<std::size_t> points;
    double ztop = p.cells.front().z1;
    for (std::size_t c = 0; c < p.cells.size(); ++c) {
        ztop = std::max(ztop, p.cells[c].z1);
        const auto count = p.cells[c].kind == pf::Kind::Prism2 ? 5 * p.cells[c].footprint.size()
                                                               : r.cell_nodes[c].size();
        for (std::size_t i = 0; i < count; ++i)
            points.insert(r.cell_nodes[c][i]);
    }
    pf::Point center{}, scale{};
    std::size_t top_count = 0;
    double umax = 0;
    for (auto i : points) {
        umax = std::max(umax,
                        std::hypot(r.displacement[3 * i],
                                   r.displacement[3 * i + 1],
                                   r.displacement[3 * i + 2]));
        if (r.nodes[i][2] == ztop) {
            ++top_count;
            center[0] += r.nodes[i][0];
            center[1] += r.nodes[i][1];
        }
    }
    if (top_count < 3)
        throw InputError(ErrorCode::INTERNAL,
                         "vem/output: insufficient top point DOFs for plane removal");
    for (std::size_t d = 0; d < 2; ++d)
        center[d] /= static_cast<double>(top_count);
    for (auto i : points)
        if (r.nodes[i][2] == ztop)
            for (std::size_t d = 0; d < 2; ++d)
                scale[d] = std::max(scale[d], std::abs(r.nodes[i][d] - center[d]));
    if (!(scale[0] > 0 && scale[1] > 0))
        throw InputError(ErrorCode::INTERNAL, "vem/output: degenerate top domain");
    std::array<std::array<double, 3>, 3> moments{};
    pf::Point rhs{};
    for (auto i : points)
        if (r.nodes[i][2] == ztop) {
            pf::Point row{
                1, (r.nodes[i][0] - center[0]) / scale[0], (r.nodes[i][1] - center[1]) / scale[1]};
            for (std::size_t a = 0; a < 3; ++a) {
                rhs[a] += row[a] * r.displacement[3 * i + 2];
                for (std::size_t b = 0; b < 3; ++b)
                    moments[a][b] += row[a] * row[b];
            }
        }
    const auto plane = solve_three(moments, rhs);
    double lo = INFINITY, hi = -INFINITY;
    for (auto i : points)
        if (r.nodes[i][2] == ztop) {
            const auto w = r.displacement[3 * i + 2] - plane[0] -
                           plane[1] * (r.nodes[i][0] - center[0]) / scale[0] -
                           plane[2] * (r.nodes[i][1] - center[1]) / scale[1];
            lo = std::min(lo, w);
            hi = std::max(hi, w);
        }
    return {hi - lo, umax};
}
// Output only point functionals (never interpret a VEM mean as a point value).
inline io::ResultsStep results(const pf::Problem& p,
                               const pf::Result& r,
                               const mesh::HexMeshArrays& arrays,
                               const solvers::fvm::FvGrid& grid,
                               const solvers::fvm::ThermalResult& thermal,
                               int rank) {
    io::ResultsStep step;
    const auto gradients = temperature_gradients(r, grid, thermal);
    std::map<Index, std::size_t> parents;
    for (std::size_t e = 0; e < arrays.elem_gid.size(); ++e)
        parents.emplace(arrays.elem_gid[e], e);
    for (std::size_t c = 0; c < p.cells.size(); ++c) {
        const auto& cell = p.cells[c];
        const auto cv = cell.source_cv;
        if (grid.cv_rank[cv] != rank)
            continue;
        const auto parent = parents.at(cell.parent_elem_gid);
        auto& out = cell.kind == pf::Kind::Hex27 ? step.hex : step.cut;
        const auto begin = static_cast<Index>(out.points.size() / 3);
        const auto n = cell.footprint.size();
        std::vector<std::size_t> ids;
        for (auto z : {cell.z0, cell.z1})
            for (auto xy : cell.footprint) {
                pf::Point point{xy[0], xy[1], z};
                auto it = std::find_if(r.cell_nodes[c].begin(), r.cell_nodes[c].end(), [&](auto i) {
                    return r.nodes[i] == point;
                });
                if (it == r.cell_nodes[c].end())
                    throw InputError(ErrorCode::INTERNAL, "vem/output: vertex mapping missing");
                ids.push_back(*it);
                out.points.insert(out.points.end(), point.begin(), point.end());
                auto temperature = thermal.T_cell[cv];
                for (std::size_t d = 0; d < 3; ++d)
                    temperature += gradients[cv][d] * (point[d] - grid.cv_centroid[cv][d]);
                out.T.push_back(temperature);
                out.U.insert(out.U.end(),
                             r.displacement.begin() + static_cast<std::ptrdiff_t>(3 * *it),
                             r.displacement.begin() + static_cast<std::ptrdiff_t>(3 * *it + 3));
            }
        if (cell.kind == pf::Kind::Hex27)
            for (std::size_t j = 0; j < 8; ++j)
                out.hex.push_back(begin + static_cast<Index>(j));
        else {
            for (std::size_t j = 0; j < 2 * n; ++j)
                out.connectivity.push_back(begin + static_cast<Index>(j));
            out.offsets.push_back(static_cast<Index>(out.connectivity.size()));
            std::vector<std::vector<std::size_t>> faces(2);
            for (std::size_t j = 0; j < n; ++j) {
                faces[0].push_back(n - 1 - j);
                faces[1].push_back(n + j);
            }
            for (std::size_t j = 0; j < n; ++j)
                faces.push_back({j, (j + 1) % n, n + (j + 1) % n, n + j});
            for (const auto& face : faces) {
                out.poly_faces.push_back(static_cast<Index>(out.face_off.size() - 1));
                for (auto j : face)
                    out.face_conn.push_back(begin + static_cast<Index>(j));
                out.face_off.push_back(static_cast<Index>(out.face_conn.size()));
            }
            out.poly_off.push_back(static_cast<Index>(out.poly_faces.size()));
        }
        const auto& attr =
            arrays.attr_table.entries.at(static_cast<std::size_t>(arrays.attribute[parent] - 1));
        out.elem_gid.push_back(arrays.elem_gid[parent]);
        out.material_id.push_back(attr.material);
        out.layer_id.push_back(arrays.attr_table.layers.at(attr.layer));
        out.cell_kind.push_back(cell.kind == pf::Kind::Hex27 ? 0 : 1);
        const double area = footprint_area(std::span<const std::array<double, 2>>{cell.footprint});
        out.volume.push_back(area * (cell.z1 - cell.z0));
    }
    return step;
}
} // namespace chipcae::solve::product
