#include "chipcae/adapt/cutcell/quadratic_state.hpp"

#include <algorithm>
#include <numeric>
#include <set>
#include <stdexcept>

namespace chipcae::adapt::cutcell::k2 {
namespace {
using Powers = std::array<std::array<unsigned, 3>, 20>;
Powers cubic_powers() {
    Powers out{};
    std::size_t i = 0;
    for (unsigned degree = 0; degree <= 3; ++degree)
        for (unsigned x = 0; x <= degree; ++x)
            for (unsigned y = 0; y <= degree - x; ++y)
                out[i++] = {x, y, degree - x - y};
    return out;
}
struct Cubic {
    Vec3 origin{}, scale{};
    std::array<std::array<double, 20>, 3> coefficients{};
    std::array<double, 20> basis(const Vec3& x) const {
        const auto powers = cubic_powers();
        std::array<double, 20> out{};
        const Vec3 y{(x[0] - origin[0]) / scale[0],
                     (x[1] - origin[1]) / scale[1],
                     (x[2] - origin[2]) / scale[2]};
        for (std::size_t i = 0; i < 20; ++i)
            out[i] = std::pow(y[0], powers[i][0]) * std::pow(y[1], powers[i][1]) *
                     std::pow(y[2], powers[i][2]);
        return out;
    }
    double value(const Vec3& x, std::size_t d) const {
        const auto b = basis(x);
        return std::inner_product(b.begin(), b.end(), coefficients[d].begin(), 0.);
    }
};
// Pivoted, twice-orthogonalised QR on all actual point DOFs of a vertex patch.
// Face/cell means are not misinterpreted as point samples. A deficient cubic
// patch fails explicitly; there is no quadratic recovery fallback for P2.
Cubic recover(const Mesh& mesh,
              const Solution& z,
              std::size_t e,
              const std::vector<std::vector<std::size_t>>& vertex_cells) {
    std::set<std::size_t> patch{e};
    for (auto v : mesh.cells[e].vertices)
        patch.insert(vertex_cells[v].begin(), vertex_cells[v].end());
    for (unsigned ring = 0; ring < 3; ++ring) {
        std::set<std::size_t> ids;
        for (auto c : patch)
            for (auto i : z.system->cells[c].ids)
                if (z.dofs[i].kind == DofKind::Vertex || z.dofs[i].kind == DofKind::EdgeMidpoint)
                    ids.insert(i);
        Cubic fit;
        fit.origin = mesh.cells[e].centroid;
        for (auto i : ids)
            for (std::size_t d = 0; d < 3; ++d)
                fit.scale[d] = std::max(fit.scale[d], std::abs(z.dofs[i].point[d] - fit.origin[d]));
        bool valid = ids.size() >= 20 && *std::min_element(fit.scale.begin(), fit.scale.end()) > 0;
        std::array<std::vector<double>, 20> columns;
        std::array<std::vector<double>, 3> rhs;
        for (auto i : ids) {
            const auto b = valid ? fit.basis(z.dofs[i].point) : std::array<double, 20>{};
            for (std::size_t j = 0; j < 20; ++j)
                columns[j].push_back(b[j]);
            for (std::size_t d = 0; d < 3; ++d)
                rhs[d].push_back(z.values[3 * i + d]);
        }
        Matrix r(20, 20);
        std::array<std::size_t, 20> permutation;
        std::iota(permutation.begin(), permutation.end(), 0);
        std::array<std::array<double, 20>, 3> qt{};
        const auto inner = [](const auto& a, const auto& b) {
            return std::inner_product(a.begin(), a.end(), b.begin(), 0.);
        };
        for (std::size_t k = 0; k < 20 && valid; ++k) {
            std::size_t pivot = k;
            for (std::size_t j = k + 1; j < 20; ++j)
                if (inner(columns[j], columns[j]) > inner(columns[pivot], columns[pivot]))
                    pivot = j;
            const double length = std::sqrt(inner(columns[pivot], columns[pivot]));
            if (!(length > 1e-10 * std::sqrt(static_cast<double>(ids.size())))) {
                valid = false;
                break;
            }
            std::swap(columns[k], columns[pivot]);
            std::swap(permutation[k], permutation[pivot]);
            for (std::size_t i = 0; i < k; ++i)
                std::swap(r(i, k), r(i, pivot));
            r(k, k) = length;
            for (auto& x : columns[k])
                x /= length;
            for (std::size_t d = 0; d < 3; ++d)
                qt[d][k] = inner(columns[k], rhs[d]);
            for (std::size_t j = k + 1; j < 20; ++j)
                for (unsigned pass = 0; pass < 2; ++pass) {
                    const double coefficient = inner(columns[k], columns[j]);
                    r(k, j) += coefficient;
                    for (std::size_t i = 0; i < ids.size(); ++i)
                        columns[j][i] -= coefficient * columns[k][i];
                }
        }
        if (valid) {
            for (std::size_t d = 0; d < 3; ++d) {
                std::array<double, 20> x{};
                for (std::size_t i = 20; i-- > 0;) {
                    double value = qt[d][i];
                    for (std::size_t j = i + 1; j < 20; ++j)
                        value -= r(i, j) * x[j];
                    x[i] = value / r(i, i);
                }
                for (std::size_t j = 0; j < 20; ++j)
                    fit.coefficients[d][permutation[j]] = x[j];
            }
            return fit;
        }
        const auto previous = patch;
        for (auto c : previous)
            for (auto v : mesh.cells[c].vertices)
                patch.insert(vertex_cells[v].begin(), vertex_cells[v].end());
    }
    throw std::runtime_error("rank-deficient cubic k2 adjoint patch");
}
Vec3 total_traction(const Mesh& mesh,
                    const MechanicsProblem& p,
                    const Solution& s,
                    std::size_t e,
                    const Vec3& x,
                    const Vec3& n) {
    return traction(
        stress(p.materials.at(mesh.cells[e].material),
               {s.cells[e].gradient(x, 0), s.cells[e].gradient(x, 1), s.cells[e].gradient(x, 2)},
               temperature_value(mesh, p, e, x)),
        n);
}
std::vector<double> mechanical_residual(const Mesh& mesh,
                                        const MechanicsProblem& p,
                                        const Solution& s,
                                        const Solution& z) {
    std::vector<std::vector<std::size_t>> vertex_cells(mesh.vertices.size());
    for (std::size_t e = 0; e < mesh.cells.size(); ++e)
        for (auto v : mesh.cells[e].vertices)
            vertex_cells[v].push_back(e);
    std::vector<double> out(mesh.cells.size());
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto fit = recover(mesh, z, e, vertex_cells);
        const auto& c = mesh.cells[e];
        const auto& material = p.materials.at(c.material);
        const double mu = material.young / (2 * (1 + material.poisson)),
                     lambda = material.young * material.poisson /
                              ((1 + material.poisson) * (1 - 2 * material.poisson));
        std::array<std::array<Vec3, 3>, 3> h{};
        for (std::size_t d = 0; d < 3; ++d)
            h[d] = hessian(s.cells[e], d);
        Vec3 div{};
        for (std::size_t d = 0; d < 3; ++d)
            for (std::size_t j = 0; j < 3; ++j)
                div[d] += mu * h[d][j][j] + (lambda + mu) * h[j][d][j];
        if (!p.temperature_gradient.empty())
            div = div - p.temperature_gradient[e] *
                            (material.young * material.expansion / (1 - 2 * material.poisson));
        for (std::size_t d = 0; d < 3; ++d) {
            out[e] += integrate_cell(mesh, e, [&](const Vec3& x) {
                return ((p.body_force ? p.body_force(x, c.material)[d] : 0) + div[d]) *
                       (fit.value(x, d) - z.cells[e].value(x, d));
            });
            for (const auto ref : c.faces) {
                const auto& face = mesh.faces[ref.face];
                bool essential = true;
                for (auto v : face.vertices)
                    essential = essential && bool(p.dirichlet(v, mesh.vertices[v], d));
                if (face.owners.size() == 1 && essential)
                    continue;
                out[e] -= integrate_face(mesh, face, [&](const Vec3& x) {
                    const auto n = face.normal * ref.sign;
                    double defect = total_traction(mesh, p, s, e, x, n)[d];
                    if (face.owners.size() == 2) {
                        const auto other = face.owners[0] == e ? face.owners[1] : face.owners[0];
                        defect = .5 * (defect - total_traction(mesh, p, s, other, x, n)[d]);
                    } else if (p.neumann)
                        defect -= p.neumann(x, n, c.material)[d];
                    return defect * (fit.value(x, d) -
                                     face_value(z.system->faces[ref.face], z.values, x, 3, d));
                });
            }
        }
        const auto& op = s.system->cells[e];
        std::vector<double> weight(3 * op.ids.size()), coefficient(30);
        for (std::size_t i = 0; i < op.ids.size(); ++i)
            for (std::size_t d = 0; d < 3; ++d) {
                const auto& dof = s.dofs[op.ids[i]];
                const auto fun = [&](const Vec3& x) { return fit.value(x, d); };
                double value = 0;
                if (dof.kind == DofKind::FaceMean)
                    value = integrate_face(mesh, mesh.faces[dof.entity], fun) /
                            mesh.faces[dof.entity].area;
                else if (dof.kind == DofKind::CellMean)
                    value = integrate_cell(mesh, dof.entity, fun) / c.volume;
                else
                    value = fun(dof.point);
                weight[3 * i + d] = value - z.values[3 * op.ids[i] + d];
            }
        for (std::size_t i = 0; i < 30; ++i)
            for (std::size_t j = 0; j < weight.size(); ++j)
                coefficient[i] += op.projection(i, j) * weight[j];
        for (std::size_t i = 0; i < weight.size(); ++i) {
            long double primal_rem = s.extended_values[3 * op.ids[i / 3] + i % 3];
            double dual_rem = weight[i];
            for (std::size_t j = 0; j < 30; ++j) {
                primal_rem -= op.polynomial_dofs(i, j) * s.cells[e].coefficients[j / 10][j % 10];
                dual_rem -= op.polynomial_dofs(i, j) * coefficient[j];
            }
            out[e] -= op.stabilization_scale * static_cast<double>(primal_rem) * dual_rem;
        }
    }
    return out;
}
} // namespace
Result<DwrReport> goal_estimates_state(const Mesh& mesh,
                                       const HeatProblem& hp,
                                       const MechanicsProblem& p,
                                       const cutcell::Solution& heat,
                                       const Solution& s,
                                       const QoiValues& qoi) {
    try {
        DwrReport out;
        const auto thermal = enriched_heat_max(mesh, hp, heat);
        if (!thermal)
            return {std::nullopt, thermal.error};
        out.goal[0] = thermal.value->estimate;
        for (std::size_t q = 1; q < 3; ++q) {
            const auto dual = solve_adjoint(s, qoi.derivative[q]);
            if (!dual)
                return {std::nullopt, dual.error};
            const auto local = mechanical_residual(mesh, p, s, *dual.value);
            std::vector<double> cell_load(mesh.cells.size()), load(heat.field.nodal.size());
            std::vector<Vec3> first_load(mesh.cells.size());
            for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
                const auto& m = p.materials.at(mesh.cells[e].material);
                const double ca = m.young * m.expansion / (1 - 2 * m.poisson);
                for (const auto ref : mesh.cells[e].faces) {
                    const auto& face = mesh.faces[ref.face];
                    const auto id = dual.value->system->faces[ref.face].ids.back();
                    for (std::size_t d = 0; d < 3; ++d)
                        cell_load[e] += ca * ref.sign * face.area * face.normal[d] *
                                        dual.value->values[3 * id + d];
                    if (!p.temperature_gradient.empty())
                        for (std::size_t j = 0; j < 3; ++j)
                            first_load[e][j] +=
                                ca * ref.sign * integrate_face(mesh, face, [&](const Vec3& x) {
                                    double zn = 0;
                                    for (std::size_t d = 0; d < 3; ++d)
                                        zn += face.normal[d] *
                                              face_value(dual.value->system->faces[ref.face],
                                                         dual.value->values,
                                                         x,
                                                         3,
                                                         d);
                                    return (x[j] - mesh.cells[e].centroid[j]) * zn;
                                });
                }
                if (!p.temperature_gradient.empty()) {
                    const auto id = dual.value->system->cells[e].ids.back();
                    for (std::size_t j = 0; j < 3; ++j)
                        first_load[e][j] -=
                            ca * mesh.cells[e].volume * dual.value->values[3 * id + j];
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
            const auto thermal_goal = heat_goal_estimate(mesh, hp, heat, load);
            if (!thermal_goal)
                return {std::nullopt, thermal_goal.error};
            // Sum the two absolute channel estimates; no fitted effectivity or
            // cancellation between thermal and mechanical residuals enters rho.
            out.goal[q].eta =
                std::abs(std::accumulate(local.begin(), local.end(), 0.)) + thermal_goal.value->eta;
            for (std::size_t e = 0; e < local.size(); ++e) {
                const double indicator =
                    std::abs(local[e]) + std::sqrt(thermal_goal.value->indicators[e]);
                out.goal[q].indicators.push_back(indicator * indicator);
            }
        }
        return {std::move(out), {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}
} // namespace chipcae::adapt::cutcell::k2
