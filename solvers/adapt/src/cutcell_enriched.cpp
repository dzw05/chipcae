#include "chipcae/adapt/cutcell/indicators.hpp"
#include "chipcae/adapt/cutcell/quadrature.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace chipcae::adapt::cutcell {
namespace {
std::size_t maximum_vertex(const Mesh& m, const Field& field) {
    std::size_t best = m.cells.front().vertices.front();
    for (const auto& c : m.cells)
        for (auto v : c.vertices)
            if (field.nodal[v] > field.nodal[best])
                best = v;
    return best;
}
class ParentCells {
    const Mesh& mesh;
    std::map<std::uint64_t, std::vector<std::size_t>> pieces;
    std::vector<std::size_t> owners;
    double tolerance;

public:
    explicit ParentCells(const Mesh& m)
        : mesh(m), owners(m.pieces.size()),
          tolerance(1e-11 * norm(m.domain.upper - m.domain.lower)) {
        for (std::size_t e = 0; e < m.cells.size(); ++e)
            for (auto p : m.cells[e].pieces) {
                pieces[m.pieces[p].leaf].push_back(p);
                owners[p] = e;
            }
    }
    Result<std::size_t> at(const Vec3& x, int material) const {
        const auto leaves = mesh.background.locate(x, tolerance);
        if (!leaves)
            return {std::nullopt, leaves.error};
        for (auto leaf : *leaves.value) {
            const auto it = pieces.find(leaf);
            if (it == pieces.end())
                continue;
            for (auto p : it->second) {
                if (mesh.pieces[p].material != material)
                    continue;
                bool inside = true;
                for (const auto& polygon : mesh.pieces[p].polygons) {
                    Vec3 n{};
                    const auto& a = mesh.vertices[polygon[0]];
                    for (std::size_t j = 1; j + 1 < polygon.size(); ++j)
                        n = n +
                            cross(mesh.vertices[polygon[j]] - a, mesh.vertices[polygon[j + 1]] - a);
                    if (dot(n, x - a) > tolerance * norm(n)) {
                        inside = false;
                        break;
                    }
                }
                if (inside)
                    return {owners[p], {}};
            }
        }
        return {std::nullopt, "enriched contribution cannot be located in its parent material"};
    }
};
// Use old nodal values at coincident vertices, and the old cell projection
// elsewhere. This explicitly defines the nonnested prolongation P.
Result<std::vector<double>> prolong(const Mesh& coarse, const Solution& s, const Mesh& fine) {
    auto values = transfer(coarse, s, fine);
    if (!values)
        return values;
    const double snap = 1e-12 * norm(coarse.domain.upper - coarse.domain.lower);
    using Key = std::array<long long, 3>;
    const auto key = [snap, &coarse](const Vec3& x) {
        Key k{};
        for (std::size_t d = 0; d < 3; ++d)
            k[d] = std::llround((x[d] - coarse.domain.lower[d]) / snap);
        return k;
    };
    std::map<Key, std::size_t> old;
    for (const auto& c : coarse.cells)
        for (auto v : c.vertices)
            old.emplace(key(coarse.vertices[v]), v);
    for (std::size_t v = 0; v < fine.vertices.size(); ++v) {
        const auto found = old.find(key(fine.vertices[v]));
        if (found != old.end())
            (*values.value)[v] = s.field.nodal[found->second];
    }
    return values;
}
double face_value(const Mesh& m, const Face& f, const Field& z, const Vec3& x) {
    Vec3 origin{}, gradient{};
    double mean = 0;
    for (std::size_t i = 0; i < f.vertices.size(); ++i) {
        const auto a = f.vertices[i], b = f.vertices[(i + 1) % f.vertices.size()];
        origin = origin + m.vertices[a];
        mean += z.nodal[a];
        gradient = gradient + cross(m.vertices[b] - m.vertices[a], f.normal) *
                                  ((z.nodal[a] + z.nodal[b]) / (2 * f.area));
    }
    const auto n = static_cast<double>(f.vertices.size());
    return mean / n + dot(gradient, x - origin / n);
}
// A Constraint may close over arrays indexed by the ORIGINAL vertex IDs.
// Never invoke it with dual-mesh IDs. Extend its prescribed coarse boundary
// trace onto new vertices instead (linear on edges, Pi_F in face interiors).
Result<std::vector<std::optional<double>>>
refined_constraints(const Mesh& coarse, const HeatProblem& p, const Solution& s, const Mesh& fine) {
    const double tolerance = 1e-11 * norm(coarse.domain.upper - coarse.domain.lower);
    std::map<Vec3, std::optional<double>> original;
    for (const auto& c : coarse.cells)
        for (auto v : c.vertices)
            original.emplace(coarse.vertices[v], p.dirichlet(v, coarse.vertices[v], 0));
    std::map<std::uint64_t, std::vector<std::size_t>> faces;
    for (std::size_t i = 0; i < coarse.faces.size(); ++i) {
        const auto& f = coarse.faces[i];
        if (f.owners.size() != 1)
            continue;
        bool essential = true;
        for (auto v : f.vertices)
            essential = essential && bool(original.at(coarse.vertices[v]));
        if (essential)
            for (auto leaf : coarse.cells[f.owners[0]].leaves)
                faces[leaf].push_back(i);
    }
    std::vector<std::optional<double>> data(fine.vertices.size());
    for (std::size_t v = 0; v < fine.vertices.size(); ++v) {
        const auto& x = fine.vertices[v];
        const auto coincident = original.find(x);
        if (coincident != original.end() && coincident->second) {
            data[v] = coincident->second;
            continue;
        }
        const auto leaves = coarse.background.locate(x, tolerance);
        if (!leaves)
            return {std::nullopt, leaves.error};
        std::set<std::size_t> candidates;
        for (auto leaf : *leaves.value) {
            const auto found = faces.find(leaf);
            if (found != faces.end())
                candidates.insert(found->second.begin(), found->second.end());
        }
        for (auto id : candidates) {
            const auto& f = coarse.faces[id];
            if (std::abs(dot(f.normal, x - f.centroid)) > tolerance)
                continue;
            bool inside = true;
            for (std::size_t j = 0; j < f.vertices.size(); ++j) {
                const auto a = f.vertices[j], b = f.vertices[(j + 1) % f.vertices.size()];
                const auto edge = coarse.vertices[b] - coarse.vertices[a];
                if (dot(cross(edge, x - coarse.vertices[a]), f.normal) < -tolerance * norm(edge)) {
                    inside = false;
                    break;
                }
            }
            if (!inside)
                continue;
            data[v] = face_value(coarse, f, s.field, x);
            for (std::size_t j = 0; j < f.vertices.size(); ++j) {
                const auto a = f.vertices[j], b = f.vertices[(j + 1) % f.vertices.size()];
                const auto edge = coarse.vertices[b] - coarse.vertices[a];
                const double length2 = dot(edge, edge);
                if (!(length2 > 0))
                    continue;
                const double t = dot(x - coarse.vertices[a], edge) / length2;
                if (t >= -1e-11 && t <= 1 + 1e-11 &&
                    norm(x - coarse.vertices[a] - edge * t) <= tolerance) {
                    data[v] = (1 - t) * s.field.nodal[a] + t * s.field.nodal[b];
                    break;
                }
            }
            break;
        }
    }
    return {std::move(data), {}};
}
} // namespace
Result<EnrichedHeatGoal>
enriched_heat_max(const Mesh& mesh, const HeatProblem& p, const Solution& s) {
    if (mesh.cells.empty() || s.field.components != 1 || !p.dirichlet)
        return {std::nullopt, "invalid enriched heat primal/problem"};
    const auto background = mesh.background.uniformly_refined();
    if (!background)
        return {std::nullopt, background.error};
    const auto rebuilt = build_mesh(*background.value, mesh.geometry, mesh.merge_fraction);
    if (!rebuilt)
        return {std::nullopt, "enriched recut: " + rebuilt.error};
    const auto& fine = *rebuilt.value;
    auto injected = prolong(mesh, s, fine);
    if (!injected)
        return {std::nullopt, injected.error};
    const auto boundary = refined_constraints(mesh, p, s, fine);
    if (!boundary)
        return {std::nullopt, boundary.error};
    HeatProblem dual_problem = p;
    dual_problem.dirichlet = [&boundary](std::size_t v, const Vec3&, std::size_t) {
        return (*boundary.value)[v];
    };
    const auto u = solve_heat(fine, dual_problem, *injected.value);
    if (!u)
        return {std::nullopt, "enriched heat: " + u.error};
    std::vector<bool> free(fine.vertices.size());
    for (auto v : u.value->free_dofs)
        free[v] = true;
    for (std::size_t v = 0; v < fine.vertices.size(); ++v)
        if (!free[v])
            (*injected.value)[v] = u.value->field.nodal[v];
    const auto vmax = maximum_vertex(fine, u.value->field);
    const auto coarse_max = maximum_vertex(mesh, s.field);
    std::vector<double> load(fine.vertices.size());
    load[vmax] = 1;
    const auto z = solve_adjoint(fine, *u.value, load);
    if (!z)
        return {std::nullopt, "enriched adjoint: " + z.error};
    std::vector<double> coarse_load(mesh.vertices.size());
    coarse_load[coarse_max] = 1;
    const auto zh = solve_adjoint(mesh, s, coarse_load);
    if (!zh)
        return {std::nullopt, zh.error};
    Solution coarse_adjoint;
    coarse_adjoint.projection = s.projection;
    coarse_adjoint.field = *zh.value;
    const auto pzh = prolong(mesh, coarse_adjoint, fine);
    if (!pzh)
        return {std::nullopt, pzh.error};
    std::vector<double> reduced(u.value->free_dofs.size());
    for (std::size_t i = 0; i < reduced.size(); ++i)
        reduced[i] = (*injected.value)[u.value->free_dofs[i]];
    const auto ap = u.value->matrix.multiply(reduced);
    std::vector<double> nodal(fine.vertices.size()), local(fine.cells.size());
    EnrichedHeatGoal out;
    out.fine_cells = fine.cells.size();
    out.fine_free_dofs = reduced.size();
    // Exact discrete residual of the enriched operator, including its VEM
    // stabilisation and essential-boundary elimination. For nonnested spaces,
    // R(P z_h) is a consistency term; dropping it is unjustified orthogonality.
    for (std::size_t i = 0; i < reduced.size(); ++i) {
        const auto v = u.value->free_dofs[i];
        const double residual = u.value->rhs[i] - ap[i], w = z.value->nodal[v] - (*pzh.value)[v];
        out.weight_norm += w * w;
        out.residual_pairing += residual * w;
        out.coarse_consistency += residual * (*pzh.value)[v];
        nodal[v] = residual * z.value->nodal[v];
    }
    out.weight_norm = std::sqrt(out.weight_norm);
    // J_f(Pu_h)-J_h(u_h), evaluated at the fine maximiser, contains the
    // prolongation and moving-argmax remainder. No smoothing is substituted
    // for the maximum whose error is being estimated.
    out.transfer_correction = (*injected.value)[vmax] - s.field.nodal[coarse_max];
    nodal[vmax] += out.transfer_correction;
    std::vector<std::size_t> touching(fine.vertices.size());
    for (const auto& c : fine.cells)
        for (auto v : c.vertices)
            ++touching[v];
    for (std::size_t e = 0; e < fine.cells.size(); ++e) {
        const auto& c = fine.cells[e];
        for (auto v : c.vertices)
            local[e] += nodal[v] / static_cast<double>(touching[v]);
        const double f0 = p.source ? p.source(c.centroid, c.material) : 0;
        const double correction = integrate_cell(fine, e, [&](const Vec3& x) {
            return ((p.source ? p.source(x, c.material) : 0) - f0) *
                   z.value->value(e, u.value->projection[e], x);
        });
        local[e] += correction;
        out.data_oscillation += correction;
    }
    if (p.neumann)
        for (const auto& f : fine.faces)
            if (f.owners.size() == 1) {
                const auto e = f.owners[0];
                const int material = fine.cells[e].material;
                const double g0 = p.neumann(f.centroid, f.normal, material);
                const double correction = integrate_face(fine, f, [&](const Vec3& x) {
                    return (p.neumann(x, f.normal, material) - g0) *
                           face_value(fine, f, *z.value, x);
                });
                local[e] += correction;
                out.data_oscillation += correction;
            }
    const ParentCells parents(mesh);
    std::vector<double> contributions(mesh.cells.size());
    for (std::size_t e = 0; e < fine.cells.size(); ++e)
        for (auto piece : fine.cells[e].pieces) {
            const auto& child = fine.pieces[piece];
            const auto parent = parents.at(child.centroid, child.material);
            if (!parent)
                return {std::nullopt, parent.error};
            contributions[*parent.value] += local[e] * child.volume / fine.cells[e].volume;
        }
    const double sum = std::accumulate(contributions.begin(), contributions.end(), 0.);
    if (!std::isfinite(sum))
        return {std::nullopt, "nonfinite enriched heat DWR"};
    out.estimate.eta = std::abs(sum);
    for (double value : contributions)
        out.estimate.indicators.push_back(value * value);
    return {std::move(out), {}};
}
} // namespace chipcae::adapt::cutcell
