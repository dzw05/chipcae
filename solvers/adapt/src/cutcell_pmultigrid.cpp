#include "chipcae/adapt/cutcell/vem2.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>
namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell::k2 {
AmgSpace vertex_auxiliary_space(const Mesh& mesh,
                                std::span<const Dof> dofs,
                                std::span<const std::size_t> free) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::PmgCoarse);
    constexpr auto absent = std::numeric_limits<std::size_t>::max();
    std::vector<Vec3> points;
    std::vector<std::size_t> reduced(3 * dofs.size(), absent),
        vertex_free(3 * mesh.vertices.size(), absent);
    for (const auto& d : dofs)
        points.push_back(d.point);
    for (std::size_t i = 0; i < free.size(); ++i)
        reduced.at(free[i]) = i;
    std::vector<std::size_t> coarse_free;
    for (std::size_t i = 0; i < dofs.size(); ++i)
        if (dofs[i].kind == DofKind::Vertex)
            for (std::size_t d = 0; d < 3; ++d)
                if (reduced[3 * i + d] != absent) {
                    const auto full = 3 * dofs[i].entity + d;
                    vertex_free[full] = coarse_free.size();
                    coarse_free.push_back(full);
                }
    auto out = amg_space(points, free, 3);
    out.vertex_space = std::make_shared<AmgSpace>(amg_space(mesh.vertices, coarse_free, 3));
    const auto projected = projections(mesh);
    if (!projected)
        throw std::runtime_error(projected.error);
    std::set<std::array<std::size_t, 2>> edges;
    for (const auto& f : mesh.faces)
        for (std::size_t j = 0; j < f.vertices.size(); ++j) {
            const auto a = f.vertices[j], b = f.vertices[(j + 1) % f.vertices.size()];
            edges.insert({std::min(a, b), std::max(a, b)});
        }
    const std::vector<std::array<std::size_t, 2>> edge_list(edges.begin(), edges.end());
    auto& p = out.vertex_prolongation;
    p.offsets.push_back(0);
    for (auto full : free) {
        const auto& dof = dofs[full / 3];
        const auto d = full % 3;
        std::vector<std::pair<std::size_t, double>> weights;
        if (dof.kind == DofKind::Vertex)
            weights.emplace_back(dof.entity, 1);
        else if (dof.kind == DofKind::EdgeMidpoint) {
            const auto& edge = edge_list.at(dof.entity);
            weights = {{edge[0], .5}, {edge[1], .5}};
        } else if (dof.kind == DofKind::FaceMean) {
            const auto& f = mesh.faces[dof.entity];
            const auto w = face_weights(mesh, f);
            for (std::size_t j = 0; j < f.vertices.size(); ++j)
                weights.emplace_back(f.vertices[j], w[j] / f.area);
        } else {
            const auto& c = mesh.cells[dof.entity];
            for (std::size_t j = 0; j < c.vertices.size(); ++j)
                weights.emplace_back(c.vertices[j],
                                     projected.value->at(dof.entity).integral[j] / c.volume);
        }
        std::sort(weights.begin(), weights.end());
        for (const auto& [vertex, weight] : weights) {
            const auto column = vertex_free[3 * vertex + d];
            if (column != absent) {
                p.columns.push_back(column);
                p.values.push_back(weight);
            }
        }
        p.offsets.push_back(p.values.size());
    }
    p.columns.shrink_to_fit();
    p.values.shrink_to_fit();
    return out;
}
} // namespace chipcae::adapt::cutcell::k2
