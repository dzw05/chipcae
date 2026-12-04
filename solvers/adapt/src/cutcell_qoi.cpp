#include "chipcae/adapt/cutcell/indicators.hpp"
#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "chipcae/adapt/cutcell/quadrature.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <limits>

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell {
namespace {
Vec3 plane_basis(const Mesh& m, const Vec3& x) {
    return {1,
            (x[0] - m.domain.lower[0]) / (m.domain.upper[0] - m.domain.lower[0]),
            (x[1] - m.domain.lower[1]) / (m.domain.upper[1] - m.domain.lower[1])};
}
Result<Vec3> solve3(std::array<Vec3, 3> a, Vec3 rhs) {
    double scale = 0;
    for (const auto& row : a)
        for (double v : row)
            scale = std::max(scale, std::abs(v));
    for (std::size_t k = 0; k < 3; ++k) {
        std::size_t pivot = k;
        for (std::size_t j = k + 1; j < 3; ++j)
            if (std::abs(a[j][k]) > std::abs(a[pivot][k]))
                pivot = j;
        if (!(std::abs(a[pivot][k]) > 1e-14 * scale))
            return {std::nullopt, "singular top-area least-squares plane"};
        std::swap(a[k], a[pivot]);
        std::swap(rhs[k], rhs[pivot]);
        for (std::size_t j = k + 1; j < 3; ++j) {
            const double f = a[j][k] / a[k][k];
            for (std::size_t l = k; l < 3; ++l)
                a[j][l] -= f * a[k][l];
            rhs[j] -= f * rhs[k];
        }
    }
    Vec3 x{};
    for (std::size_t ii = 3; ii > 0; --ii) {
        const auto i = ii - 1;
        double v = rhs[i];
        for (std::size_t j = i + 1; j < 3; ++j)
            v -= a[i][j] * x[j];
        x[i] = v / a[i][i];
    }
    return {x, {}};
}
} // namespace
Result<QoiValues> quantities(const Mesh& mesh,
                             const HeatProblem&,
                             const MechanicsProblem& p,
                             const Solution& heat,
                             const Solution& mechanics,
                             double reference,
                             const TractionRestriction* restriction) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::DwrDual);
    if (mechanics.field.quadratic)
        return k2::quantities_state(
            mesh, p, heat, *mechanics.field.quadratic, reference, restriction);
    if (heat.field.components != 1 || mechanics.field.components != 3 ||
        p.delta_temperature.size() != mesh.cells.size() || !std::isfinite(reference))
        return {std::nullopt, "invalid QoI solution dimensions/reference"};
    QoiValues out;
    std::size_t maximum_vertex = 0;
    double maximum = -std::numeric_limits<double>::infinity();
    for (const auto& c : mesh.cells)
        for (auto v : c.vertices)
            if (heat.field.nodal[v] > maximum) {
                maximum = heat.field.nodal[v];
                maximum_vertex = v;
            }
    out.value[0] = maximum - reference;
    // The reported output is the nodal maximum. Use its actual subgradient;
    // a cell-average mollifier estimates a different functional on adaptive meshes.
    out.derivative[0].resize(mesh.vertices.size());
    out.derivative[0][maximum_vertex] = 1;
    const double tolerance = 1e-12 * norm(mesh.domain.upper - mesh.domain.lower);
    std::array<Vec3, 3> gram{};
    std::vector<Vec3> plane_load(mesh.vertices.size());
    std::vector<bool> top_vertex(mesh.vertices.size());
    for (const auto& f : mesh.faces) {
        bool top = f.owners.size() == 1;
        for (auto v : f.vertices)
            top = top && std::abs(mesh.vertices[v][2] - mesh.domain.upper[2]) < tolerance;
        if (!top)
            continue;
        Vec3 origin{};
        for (auto v : f.vertices) {
            origin = origin + mesh.vertices[v];
            top_vertex[v] = true;
        }
        origin = origin / static_cast<double>(f.vertices.size());
        std::vector<Vec3> gradient(f.vertices.size());
        for (std::size_t i = 0; i < f.vertices.size(); ++i) {
            const auto j = (i + 1) % f.vertices.size();
            const auto g =
                cross(mesh.vertices[f.vertices[j]] - mesh.vertices[f.vertices[i]], f.normal) /
                (2 * f.area);
            gradient[i] = gradient[i] + g;
            gradient[j] = gradient[j] + g;
        }
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = 0; j < 3; ++j)
                gram[i][j] += integrate_face(mesh, f, [&](const Vec3& x) {
                    const auto b = plane_basis(mesh, x);
                    return b[i] * b[j];
                });
        for (std::size_t v = 0; v < f.vertices.size(); ++v)
            for (std::size_t d = 0; d < 3; ++d)
                plane_load[f.vertices[v]][d] += integrate_face(mesh, f, [&](const Vec3& x) {
                    return plane_basis(mesh, x)[d] * (1. / static_cast<double>(f.vertices.size()) +
                                                      dot(gradient[v], x - origin));
                });
    }
    Vec3 rhs{};
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v)
        rhs = rhs + plane_load[v] * mechanics.field.nodal[3 * v + 2];
    const auto plane = solve3(gram, rhs);
    if (!plane)
        return {std::nullopt, plane.error};
    double hi = -std::numeric_limits<double>::infinity(), lo = -hi;
    std::size_t imax = 0, imin = 0;
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v)
        if (top_vertex[v]) {
            const double z = mechanics.field.nodal[3 * v + 2] -
                             dot(*plane.value, plane_basis(mesh, mesh.vertices[v]));
            if (z > hi) {
                hi = z;
                imax = v;
            }
            if (z < lo) {
                lo = z;
                imin = v;
            }
        }
    out.value[1] = hi - lo;
    out.top_plane = *plane.value;
    out.warp_vertices = {imax, imin};
    out.warp_extrema = {hi, lo};
    // Exact subgradient of the reported nodal PV at the CURRENT extrema.
    // A 2h area average changes both the functional and its support as the
    // mesh changes. Point evaluation here needs no mesh-dependent mollifier.
    std::vector<double> load(mechanics.field.nodal.size());
    load[3 * imax + 2] += 1;
    load[3 * imin + 2] -= 1;
    Vec3 moments{};
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
        moments = moments + plane_basis(mesh, mesh.vertices[v]) * load[3 * v + 2];
    }
    const auto correction = solve3(gram, moments);
    if (!correction)
        return {std::nullopt, correction.error};
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v)
        load[3 * v + 2] -= dot(plane_load[v], *correction.value);
    out.derivative[1] = std::move(load);
    out.derivative[2].resize(mechanics.field.nodal.size());
    double norm_squared = 0;
    out.interface_area.resize(mesh.faces.size());
    for (std::size_t i = 0; i < mesh.faces.size(); ++i) {
        const auto& f = mesh.faces[i];
        if (f.owners.size() != 2 ||
            mesh.cells[f.owners[0]].material == mesh.cells[f.owners[1]].material)
            continue;
        const auto retained = restriction ? restricted_interface_area(mesh, f, *restriction)
                                          : Result<double>{f.area, {}};
        if (!retained)
            return {std::nullopt, retained.error};
        out.interface_area[i] = *retained.value;
    }
    for (const auto& f : mesh.faces)
        if (f.owners.size() == 2 &&
            mesh.cells[f.owners[0]].material != mesh.cells[f.owners[1]].material) {
            Vec3 t{};
            for (auto e : f.owners)
                t = t + traction(stress(p.materials.at(mesh.cells[e].material),
                                        {mechanics.field.gradient[0][e],
                                         mechanics.field.gradient[1][e],
                                         mechanics.field.gradient[2][e]},
                                        p.delta_temperature[e]),
                                 f.normal) *
                            .5;
            norm_squared +=
                out.interface_area[static_cast<std::size_t>(&f - mesh.faces.data())] * dot(t, t);
            // Orient all interface normals from the die (or lower material id).
            const auto a = f.owners[0], b = f.owners[1];
            const int ma = mesh.cells[a].material, mb = mesh.cells[b].material;
            const bool touches_die =
                restriction && (ma == restriction->die_material || mb == restriction->die_material);
            const bool reverse = touches_die ? mb == restriction->die_material : ma > mb;
            const auto force = t * (reverse ? -f.area : f.area);
            const auto center =
                restriction
                    ? Vec3{restriction->center[0], restriction->center[1], restriction->bottom}
                    : (mesh.domain.lower + mesh.domain.upper) * .5;
            out.interface_force = out.interface_force + force;
            out.interface_moment = out.interface_moment + cross(f.centroid - center, force);
        }
    out.value[2] = std::sqrt(norm_squared);
    if (out.value[2] > 0)
        for (const auto& f : mesh.faces)
            if (f.owners.size() == 2 &&
                mesh.cells[f.owners[0]].material != mesh.cells[f.owners[1]].material) {
                Vec3 t{};
                for (auto e : f.owners)
                    t = t + traction(stress(p.materials.at(mesh.cells[e].material),
                                            {mechanics.field.gradient[0][e],
                                             mechanics.field.gradient[1][e],
                                             mechanics.field.gradient[2][e]},
                                            p.delta_temperature[e]),
                                     f.normal) *
                                .5;
                for (auto e : f.owners)
                    for (std::size_t j = 0; j < mesh.cells[e].vertices.size(); ++j)
                        for (std::size_t d = 0; d < 3; ++d) {
                            std::array<Vec3, 3> g{};
                            g[d] = mechanics.projection[e].gradients[j];
                            const auto variation =
                                traction(stress(p.materials.at(mesh.cells[e].material), g, 0),
                                         f.normal) *
                                .5;
                            out.derivative[2][3 * mesh.cells[e].vertices[j] + d] +=
                                out.interface_area[static_cast<std::size_t>(&f -
                                                                            mesh.faces.data())] /
                                out.value[2] * dot(t, variation);
                        }
            }
    for (double q : out.value)
        if (!std::isfinite(q))
            return {std::nullopt, "nonfinite discrete QoI"};
    return {std::move(out), {}};
}
} // namespace chipcae::adapt::cutcell
