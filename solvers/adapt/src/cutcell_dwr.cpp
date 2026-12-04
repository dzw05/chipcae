#include "chipcae/adapt/cutcell/indicators.hpp"
#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "chipcae/adapt/cutcell/quadrature.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numeric>

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell {
namespace {
bool top_face(const Mesh& mesh, const Face& f) {
    if (f.owners.size() != 1)
        return false;
    const double tolerance = 1e-12 * norm(mesh.domain.upper - mesh.domain.lower);
    for (auto v : f.vertices)
        if (std::abs(mesh.vertices[v][2] - mesh.domain.upper[2]) > tolerance)
            return false;
    return true;
}
bool essential_face(const Mesh& mesh, const Face& f, const Constraint& constraint, std::size_t d) {
    for (auto v : f.vertices)
        if (!constraint(v, mesh.vertices[v], d))
            return false;
    return true;
}
Result<std::vector<double>>
residual(const Mesh& mesh,
         const Solution& primal,
         const Field& adjoint,
         const std::function<Vec3(std::size_t, const Vec3&)>& flux,
         const std::function<Vec3(const Vec3&, int)>& source,
         const std::function<Vec3(const Vec3&, const Vec3&, int)>& neumann,
         const Constraint& constraint) {
    const auto fit = enrich(mesh, adjoint);
    if (!fit)
        return {std::nullopt, fit.error};
    std::vector<double> contributions(mesh.cells.size());
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& c = mesh.cells[e];
        const auto f = source ? source(c.centroid, c.material) : Vec3{};
        for (std::size_t d = 0; d < primal.field.components; ++d) {
            const auto w = [&](const Vec3& x) {
                return (*fit.value)[e][d](x) - adjoint.value(e, primal.projection[e], x, d);
            };
            contributions[e] += f[d] * integrate_cell(mesh, e, w);
            for (const auto ref : c.faces) {
                const auto& face = mesh.faces[ref.face];
                const auto n = face.normal * ref.sign;
                double defect = 0;
                if (face.owners.size() == 2) {
                    const auto other = face.owners[0] == e ? face.owners[1] : face.owners[0];
                    defect = .5 * (flux(e, n)[d] - flux(other, n)[d]);
                } else if (!essential_face(mesh, face, constraint, d)) {
                    const auto prescribed =
                        neumann ? neumann(face.centroid, n, c.material) : Vec3{};
                    defect = flux(e, n)[d] - prescribed[d];
                }
                // The enhanced face trace and the cell affine projection have different
                // means on general polygons. Integrate the discrete trace through Pi_F.
                const double face_defect =
                    integrate_face(
                        mesh, face, [&](const Vec3& x) { return (*fit.value)[e][d](x); }) -
                    integrate_face_field(mesh, face, adjoint, d);
                contributions[e] -= defect * face_defect;
            }
        }
    }
    return {std::move(contributions), {}};
}
Result<std::vector<double>>
heat_residual(const Mesh& mesh, const HeatProblem& p, const Solution& s, const Field& z) {
    auto result = residual(
        mesh,
        s,
        z,
        [&](std::size_t e, const Vec3& n) {
            return Vec3{p.materials.at(mesh.cells[e].material).conductivity *
                            dot(s.field.gradient[0][e], n),
                        0,
                        0};
        },
        [&](const Vec3& x, int m) { return Vec3{p.source ? p.source(x, m) : 0, 0, 0}; },
        [&](const Vec3& x, const Vec3& n, int m) {
            return Vec3{p.neumann ? p.neumann(x, n, m) : 0, 0, 0};
        },
        p.dirichlet);
    if (!result)
        return result;
    const auto recovered = enrich(mesh, z);
    if (!recovered)
        return {std::nullopt, recovered.error};
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& c = mesh.cells[e];
        const auto& projection = s.projection[e];
        const auto n = c.vertices.size();
        double trace = 0;
        for (const auto& g : projection.gradients)
            trace += p.materials.at(c.material).conductivity * c.volume * dot(g, g);
        for (std::size_t i = 0; i < n; ++i) {
            long double primal = 0, weight = 0;
            for (std::size_t j = 0; j < n; ++j) {
                const auto v = c.vertices[j];
                primal += static_cast<long double>(projection.remainder(i, j)) * s.field.nodal[v];
                weight += static_cast<long double>(projection.remainder(i, j)) *
                          ((*recovered.value)[e][0](mesh.vertices[v]) - z.nodal[v]);
            }
            (*result.value)[e] -=
                trace / static_cast<double>(n) * static_cast<double>(primal * weight);
        }
    }
    return result;
}
GoalEstimate goal_from_contributions(std::span<const double> residuals) {
    GoalEstimate goal;
    double sum = 0;
    for (double r : residuals) {
        sum += std::abs(r);
        goal.indicators.push_back(r * r);
    }
    goal.eta = std::abs(sum);
    return goal;
}
} // namespace
std::vector<double> regularised_point_load(
    const Mesh& mesh, std::size_t vertex, std::size_t components, std::size_t component, bool top) {
    std::vector<double> load(mesh.vertices.size() * components);
    const auto projected = projections(mesh);
    if (vertex >= mesh.vertices.size() || component >= components || !projected)
        return load;
    double h = std::numeric_limits<double>::infinity();
    for (const auto& c : mesh.cells)
        if (std::binary_search(c.vertices.begin(), c.vertices.end(), vertex))
            h = std::min(h, std::cbrt(c.background_volume));
    const auto& point = mesh.vertices[vertex];
    const double epsilon = 2 * h;
    double measure = 0;
    if (top) {
        for (const auto& f : mesh.faces)
            if (top_face(mesh, f) && norm(f.centroid - point) <= epsilon) {
                const auto w = face_weights(mesh, f);
                measure += f.area;
                for (std::size_t j = 0; j < w.size(); ++j)
                    load[components * f.vertices[j] + component] += w[j];
            }
    } else {
        for (std::size_t e = 0; e < mesh.cells.size(); ++e)
            if (norm(mesh.cells[e].centroid - point) <= epsilon) {
                const auto& c = mesh.cells[e];
                measure += c.volume;
                for (std::size_t j = 0; j < c.vertices.size(); ++j)
                    load[components * c.vertices[j] + component] +=
                        (*projected.value)[e].integral[j];
            }
    }
    if (measure > 0)
        for (double& value : load)
            value /= measure;
    return load;
}
Result<GoalEstimate> heat_goal_estimate(const Mesh& mesh,
                                        const HeatProblem& p,
                                        const Solution& s,
                                        std::span<const double> load) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::DwrDual);
    const auto z = solve_adjoint(mesh, s, load);
    if (!z)
        return {std::nullopt, z.error};
    if (std::getenv("CHIPCAE_CUTCELL_TRACE_MARKS")) {
        const auto recovered = enrich(mesh, *z.value);
        if (!recovered)
            return {std::nullopt, recovered.error};
        double norm_squared = 0;
        for (std::size_t e = 0; e < mesh.cells.size(); ++e)
            norm_squared += integrate_cell(mesh, e, [&](const Vec3& x) {
                const double weight =
                    (*recovered.value)[e][0](x) - z.value->value(e, s.projection[e], x);
                return weight * weight;
            });
        std::vector<double> reduced(s.free_dofs.size());
        for (std::size_t i = 0; i < reduced.size(); ++i)
            reduced[i] = s.field.nodal[s.free_dofs[i]];
        const auto product = s.matrix.multiply(reduced);
        long double coarse_pairing = 0;
        for (std::size_t i = 0; i < reduced.size(); ++i)
            coarse_pairing +=
                static_cast<long double>(s.rhs[i] - product[i]) * z.value->nodal[s.free_dofs[i]];
        std::cout << "thermal_dual recovered_P2_weight_L2=" << std::sqrt(norm_squared)
                  << " same_space_residual_pairing=" << static_cast<double>(coarse_pairing)
                  << std::endl;
    }
    const auto rho = heat_residual(mesh, p, s, *z.value);
    if (!rho)
        return {std::nullopt, rho.error};
    return {goal_from_contributions(*rho.value), {}};
}
} // namespace chipcae::adapt::cutcell
namespace chipcae::adapt::cutcell {
Result<DwrReport> goal_estimates(const Mesh& mesh,
                                 const HeatProblem& heat_problem,
                                 const MechanicsProblem& mechanics_problem,
                                 const Solution& heat,
                                 const Solution& mechanics,
                                 const QoiValues& quantities) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::DwrDual);
    if (mechanics.field.quadratic)
        return k2::goal_estimates_state(
            mesh, heat_problem, mechanics_problem, heat, *mechanics.field.quadratic, quantities);
    DwrReport out;
    const auto thermal = enriched_heat_max(mesh, heat_problem, heat);
    if (!thermal)
        return {std::nullopt, thermal.error};
    out.goal[0] = thermal.value->estimate;
    const auto total_traction = [&](std::size_t e, const Vec3& n) {
        return traction(stress(mechanics_problem.materials.at(mesh.cells[e].material),
                               {mechanics.field.gradient[0][e],
                                mechanics.field.gradient[1][e],
                                mechanics.field.gradient[2][e]},
                               mechanics_problem.delta_temperature[e]),
                        n);
    };
    for (std::size_t q = 1; q < kQoiCount; ++q) {
        const auto z = solve_adjoint(mesh, mechanics, quantities.derivative[q]);
        if (!z)
            return {std::nullopt, "mechanics adjoint goal " + std::to_string(q) + ": " + z.error};
        const auto mechanical_residual = residual(mesh,
                                                  mechanics,
                                                  *z.value,
                                                  total_traction,
                                                  mechanics_problem.body_force,
                                                  mechanics_problem.neumann,
                                                  mechanics_problem.dirichlet);
        if (!mechanical_residual)
            return {std::nullopt, mechanical_residual.error};
        // Chain the mechanics adjoint through the cellwise thermal-strain load into heat.
        std::vector<double> temperature_load(mesh.vertices.size()), cell_load(mesh.cells.size());
        for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
            const auto& m = mechanics_problem.materials.at(mesh.cells[e].material);
            const double c_alpha = m.young * m.expansion / (1 - 2 * m.poisson);
            cell_load[e] = mesh.cells[e].volume * c_alpha *
                           (z.value->gradient[0][e][0] + z.value->gradient[1][e][1] +
                            z.value->gradient[2][e][2]);
        }
        if (q == 2 && quantities.value[2] > 0)
            for (const auto& f : mesh.faces)
                if (f.owners.size() == 2 &&
                    mesh.cells[f.owners[0]].material != mesh.cells[f.owners[1]].material) {
                    const auto t = (total_traction(f.owners[0], f.normal) +
                                    total_traction(f.owners[1], f.normal)) *
                                   .5;
                    for (auto e : f.owners) {
                        const auto variation =
                            traction(stress(mechanics_problem.materials.at(mesh.cells[e].material),
                                            {},
                                            1),
                                     f.normal) *
                            .5;
                        cell_load[e] +=
                            quantities
                                .interface_area[static_cast<std::size_t>(&f - mesh.faces.data())] /
                            quantities.value[2] * dot(t, variation);
                    }
                }
        for (std::size_t e = 0; e < mesh.cells.size(); ++e)
            for (std::size_t j = 0; j < mesh.cells[e].vertices.size(); ++j)
                temperature_load[mesh.cells[e].vertices[j]] +=
                    cell_load[e] * heat.projection[e].integral[j] / mesh.cells[e].volume;
        const auto zt = solve_adjoint(mesh, heat, temperature_load);
        if (!zt)
            return {std::nullopt, zt.error};
        const auto thermal_residual = heat_residual(mesh, heat_problem, heat, *zt.value);
        if (!thermal_residual)
            return {std::nullopt, thermal_residual.error};
        std::vector<double> combined(mesh.cells.size());
        for (std::size_t e = 0; e < combined.size(); ++e)
            combined[e] =
                std::abs((*mechanical_residual.value)[e]) + std::abs((*thermal_residual.value)[e]);
        out.goal[q] = goal_from_contributions(combined);
    }
    return {std::move(out), {}};
}
} // namespace chipcae::adapt::cutcell
