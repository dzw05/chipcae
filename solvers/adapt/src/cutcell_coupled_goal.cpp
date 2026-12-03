#include "cutcell_coupled_goal.hpp"

#include "cutcell_memory_ledger.hpp"

#include <stdexcept>
namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell::detail {
Result<std::vector<double>> thermal_goal_load(const Mesh& mesh,
                                              const k2::Problem& p,
                                              const Solution& heat,
                                              const k2::Solution& dual,
                                              const QoiValues& qoi,
                                              std::size_t q) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::DwrDual);
    try {
        const auto valid = validate_material_cells(mesh);
        if (!valid)
            return {std::nullopt, valid.error};
        if (q < 1 || q >= kQoiCount || !dual.system ||
            dual.system->cells.size() != mesh.cells.size() ||
            dual.system->faces.size() != mesh.faces.size() ||
            heat.projection.size() != mesh.cells.size() ||
            heat.field.nodal.size() != mesh.vertices.size() ||
            (!p.temperature_gradient.empty() && p.temperature_gradient.size() != mesh.cells.size()))
            return {std::nullopt, "invalid thermal transpose dimensions/goal"};
        std::vector<double> cell_load(mesh.cells.size()), load(heat.field.nodal.size());
        std::vector<Vec3> first_load(mesh.cells.size());
        for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
            const auto& m = p.materials.at(mesh.cells[e].material);
            const double ca = m.young * m.expansion / (1 - 2 * m.poisson);
            for (const auto ref : mesh.cells[e].faces) {
                const auto& face = mesh.faces[ref.face];
                const auto id = dual.system->faces[ref.face].ids.back();
                for (std::size_t d = 0; d < 3; ++d)
                    cell_load[e] +=
                        ca * ref.sign * face.area * face.normal[d] * dual.values[3 * id + d];
                if (!p.temperature_gradient.empty())
                    for (std::size_t j = 0; j < 3; ++j)
                        first_load[e][j] +=
                            ca * ref.sign * k2::integrate_face(mesh, face, [&](const Vec3& x) {
                                double zn = 0;
                                for (std::size_t d = 0; d < 3; ++d)
                                    zn += face.normal[d] *
                                          k2::face_value(
                                              dual.system->faces[ref.face], dual.values, x, 3, d);
                                return (x[j] - mesh.cells[e].centroid[j]) * zn;
                            });
            }
            if (!p.temperature_gradient.empty()) {
                const auto id = dual.system->cells[e].ids.back();
                for (std::size_t j = 0; j < 3; ++j)
                    first_load[e][j] -= ca * mesh.cells[e].volume * dual.values[3 * id + j];
            }
        }
        if (q == 2 && qoi.value[2] > 0)
            for (std::size_t f = 0; f < mesh.faces.size(); ++f) {
                const auto& face = mesh.faces[f];
                if (face.owners.size() != 2 ||
                    mesh.cells[face.owners[0]].material == mesh.cells[face.owners[1]].material)
                    continue;
                for (auto e : face.owners) {
                    const auto variation =
                        traction(stress(p.materials.at(mesh.cells[e].material), {}, 1),
                                 face.normal) *
                        .5;
                    cell_load[e] +=
                        dot(qoi.interface_traction_integral[f], variation) / qoi.value[2];
                    if (!p.temperature_gradient.empty())
                        for (std::size_t j = 0; j < 3; ++j)
                            first_load[e][j] += dot(qoi.interface_traction_x_integral[f][j] -
                                                        qoi.interface_traction_integral[f] *
                                                            mesh.cells[e].centroid[j],
                                                    variation) /
                                                qoi.value[2];
                }
            }

        for (std::size_t e = 0; e < mesh.cells.size(); ++e)
            for (std::size_t j = 0; j < mesh.cells[e].vertices.size(); ++j)
                load[mesh.cells[e].vertices[j]] +=
                    cell_load[e] * heat.projection[e].integral[j] / mesh.cells[e].volume +
                    dot(first_load[e], heat.projection[e].gradients[j]);
        return {std::move(load), {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}
} // namespace chipcae::adapt::cutcell::detail
