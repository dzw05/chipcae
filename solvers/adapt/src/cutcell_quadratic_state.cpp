#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "cutcell_fine_operator.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell::k2 {
namespace {
Vec3 plane_basis(const Mesh& m, const Vec3& x) {
    return {1,
            (x[0] - m.domain.lower[0]) / (m.domain.upper[0] - m.domain.lower[0]),
            (x[1] - m.domain.lower[1]) / (m.domain.upper[1] - m.domain.lower[1])};
}
Vec3 solve3(std::array<Vec3, 3> a, Vec3 b) {
    for (std::size_t k = 0; k < 3; ++k) {
        std::size_t pivot = k;
        for (std::size_t j = k + 1; j < 3; ++j)
            if (std::abs(a[j][k]) > std::abs(a[pivot][k]))
                pivot = j;
        if (!(std::abs(a[pivot][k]) > 0))
            throw std::runtime_error("singular quadratic top plane");
        std::swap(a[k], a[pivot]);
        std::swap(b[k], b[pivot]);
        for (std::size_t j = k + 1; j < 3; ++j) {
            const double ratio = a[j][k] / a[k][k];
            for (std::size_t l = k; l < 3; ++l)
                a[j][l] -= ratio * a[k][l];
            b[j] -= ratio * b[k];
        }
    }
    Vec3 x{};
    for (std::size_t i = 3; i-- > 0;) {
        double value = b[i];
        for (std::size_t j = i + 1; j < 3; ++j)
            value -= a[i][j] * x[j];
        x[i] = value / a[i][i];
    }
    return x;
}
double shape(const FaceOperator& f, std::size_t column, const Vec3& x) {
    const double u = dot(x - f.origin, f.axes[0]), v = dot(x - f.origin, f.axes[1]);
    const std::array<double, 6> b{1, u, v, u * u, v * v, u * v};
    double sum = 0;
    for (std::size_t j = 0; j < 6; ++j)
        sum += b[j] * f.projection(j, column);
    return sum;
}
Vec3 cell_traction(const Mesh& m,
                   const MechanicsProblem& p,
                   const Solution& s,
                   std::size_t e,
                   const Vec3& x,
                   const Vec3& normal) {
    const auto& poly = s.cells[e];
    return traction(stress(p.materials.at(m.cells[e].material),
                           {poly.gradient(x, 0), poly.gradient(x, 1), poly.gradient(x, 2)},
                           temperature_value(m, p, e, x)),
                    normal);
}
class Evaluator {
    const Mesh& mesh;
    const Solution& solution;
    std::vector<std::size_t> owner;
    std::map<std::uint64_t, std::vector<std::size_t>> leaves;
    std::vector<std::vector<std::pair<Vec3, double>>> planes;
    std::map<Vec3, std::size_t> points;
    double tolerance;

public:
    Evaluator(const Mesh& m, const Solution& s)
        : mesh(m), solution(s), owner(m.pieces.size()), planes(m.pieces.size()),
          tolerance(1e-11 * norm(m.domain.upper - m.domain.lower)) {
        for (std::size_t e = 0; e < m.cells.size(); ++e)
            for (auto p : m.cells[e].pieces)
                owner[p] = e;
        for (std::size_t p = 0; p < m.pieces.size(); ++p) {
            leaves[m.pieces[p].leaf].push_back(p);
            for (const auto& polygon : m.pieces[p].polygons) {
                const auto a = m.vertices[polygon.front()];
                Vec3 normal{};
                for (std::size_t j = 1; j + 1 < polygon.size(); ++j)
                    normal =
                        normal + cross(m.vertices[polygon[j]] - a, m.vertices[polygon[j + 1]] - a);
                const auto length = norm(normal);
                if (length > 0)
                    planes[p].push_back({normal / length, dot(normal / length, a)});
            }
        }
        for (std::size_t i = 0; i < s.dofs.size(); ++i)
            if (s.dofs[i].kind == DofKind::Vertex || s.dofs[i].kind == DofKind::EdgeMidpoint)
                points.emplace(s.dofs[i].point, i);
    }
    double value(const Vec3& x, std::size_t d) const {
        const auto point = points.find(x);
        if (point != points.end())
            return solution.values[3 * point->second + d];
        const auto located = mesh.background.locate(x, tolerance);
        if (!located)
            throw std::runtime_error(located.error);
        for (auto leaf : *located.value) {
            const auto entry = leaves.find(leaf);
            if (entry == leaves.end())
                continue;
            for (auto p : entry->second) {
                bool inside = true;
                for (const auto& [normal, offset] : planes[p])
                    if (dot(normal, x) > offset + tolerance) {
                        inside = false;
                        break;
                    }
                if (inside)
                    return solution.cells[owner[p]].value(x, d);
            }
        }
        throw std::runtime_error("quadratic transfer point outside retained old pieces");
    }
};
} // namespace
cutcell::Field vertex_field(const Mesh& mesh, std::shared_ptr<Solution> quadratic) {
    cutcell::Field field;
    field.components = 3;
    field.nodal.resize(3 * mesh.vertices.size());
    field.mean.resize(mesh.cells.size());
    for (auto& gradient : field.gradient)
        gradient.resize(mesh.cells.size());
    for (std::size_t i = 0; i < quadratic->dofs.size(); ++i)
        if (quadratic->dofs[i].kind == DofKind::Vertex)
            for (std::size_t d = 0; d < 3; ++d)
                field.nodal[3 * quadratic->dofs[i].entity + d] = quadratic->values[3 * i + d];
    for (std::size_t e = 0; e < mesh.cells.size(); ++e)
        for (std::size_t d = 0; d < 3; ++d) {
            field.mean[e][d] = quadratic->cells[e].value(mesh.cells[e].centroid, d);
            field.gradient[d][e] = quadratic->cells[e].gradient(mesh.cells[e].centroid, d);
        }
    field.quadratic = std::move(quadratic);
    return field;
}
static Result<cutcell::Solution> mechanics_state_impl(const Mesh& mesh,
                                                      const MechanicsProblem& p,
                                                      std::span<const double> initial,
                                                      std::optional<detail::FineOperator> mode,
                                                      bool recompute) {
    Problem problem;
    // Product state has no direct-solver opt-in, including at small levels.
    problem.verification_direct = false;
    problem.materials = p.materials;
    problem.delta_temperature = p.delta_temperature;
    problem.temperature_gradient = p.temperature_gradient;
    problem.source = p.body_force;
    problem.neumann = p.neumann;
    // Package constraints are coordinate based and apply to all P2 entities.
    problem.dirichlet = [&](const Vec3& x, std::size_t d) { return p.dirichlet(0, x, d); };
    auto result = mode ? (recompute ? detail::solve_mechanics_recomputed(mesh, problem, initial)
                                    : detail::solve_mechanics_with(mesh, problem, *mode, initial))
                       : solve_mechanics(mesh, problem, initial);
    if (!result)
        return {std::nullopt, result.error};
    cutcell::Solution out;
    out.solver_stats = result.value->solver_stats;
    out.iterations = result.value->iterations;
    out.relative_residual = result.value->relative_residual;
    out.free_dofs = result.value->system->free_indices;
    const auto projection = projections(mesh);
    if (!projection)
        return {std::nullopt, projection.error};
    out.projection = *projection.value;
    out.stabilization.resize(mesh.cells.size());
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& op = result.value->system->cells[e];
        for (std::size_t i = 0; i < 3 * op.ids.size(); ++i) {
            long double rem = result.value->extended_values[3 * op.ids[i / 3] + i % 3];
            for (std::size_t j = 0; j < 30; ++j)
                rem -=
                    op.polynomial_dofs(i, j) * result.value->cells[e].coefficients[j / 10][j % 10];
            out.stabilization[e] += op.stabilization_scale * static_cast<double>(rem * rem);
        }
    }
    out.field = vertex_field(mesh, std::make_shared<Solution>(std::move(*result.value)));
    return {std::move(out), {}};
}
Result<cutcell::Solution>
mechanics_state(const Mesh& mesh, const MechanicsProblem& p, std::span<const double> initial) {
    return mechanics_state_impl(mesh, p, initial, std::nullopt, false);
}
Result<cutcell::Solution> detail::mechanics_state_with(const Mesh& mesh,
                                                       const MechanicsProblem& p,
                                                       FineOperator mode,
                                                       std::span<const double> initial,
                                                       bool recompute) {
    return mechanics_state_impl(mesh, p, initial, mode, recompute);
}
Result<std::vector<double>>
transfer_state(const Mesh& old, const Solution& field, const Mesh& next) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::TransferHistory);
    try {
        const Evaluator evaluate(old, field);
        const auto dofs = layout(next);
        std::vector<double> out(3 * dofs.size());
        for (std::size_t i = 0; i < dofs.size(); ++i)
            for (std::size_t d = 0; d < 3; ++d) {
                const auto fun = [&](const Vec3& x) { return evaluate.value(x, d); };
                double value = 0;
                if (dofs[i].kind == DofKind::FaceMean)
                    value = integrate_face(next, next.faces[dofs[i].entity], fun) /
                            next.faces[dofs[i].entity].area;
                else if (dofs[i].kind == DofKind::CellMean)
                    value = integrate_cell(next, dofs[i].entity, fun) /
                            next.cells[dofs[i].entity].volume;
                else
                    value = fun(dofs[i].point);
                out[3 * i + d] = value;
            }
        return {std::move(out), {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}
Result<QoiValues> quantities_state(const Mesh& mesh,
                                   const MechanicsProblem& p,
                                   const cutcell::Solution& heat,
                                   const Solution& s,
                                   double reference,
                                   const TractionRestriction* restriction) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::DwrDual);
    try {
        if (p.delta_temperature.size() != mesh.cells.size())
            return {std::nullopt, "quadratic QoI temperature dimension mismatch"};
        QoiValues out;
        std::size_t imax_t = 0;
        double maximum = -std::numeric_limits<double>::infinity();
        for (const auto& c : mesh.cells)
            for (auto v : c.vertices)
                if (heat.field.nodal[v] > maximum) {
                    maximum = heat.field.nodal[v];
                    imax_t = v;
                }
        out.value[0] = maximum - reference;
        out.derivative[0].resize(heat.field.nodal.size());
        out.derivative[0][imax_t] = 1;
        std::array<Vec3, 3> gram{};
        std::vector<Vec3> plane_load(s.dofs.size());
        std::vector<std::size_t> top;
        for (std::size_t f = 0; f < mesh.faces.size(); ++f) {
            const auto& face = mesh.faces[f];
            bool is_top = face.owners.size() == 1;
            for (auto v : face.vertices)
                is_top = is_top && std::abs(mesh.vertices[v][2] - mesh.domain.upper[2]) <
                                       1e-12 * norm(mesh.domain.upper - mesh.domain.lower);
            if (!is_top)
                continue;
            const auto& op = s.system->faces[f];
            for (auto id : op.ids)
                if (s.dofs[id].kind == DofKind::Vertex)
                    top.push_back(id);
            for (std::size_t a = 0; a < 3; ++a)
                for (std::size_t b = 0; b < 3; ++b)
                    gram[a][b] += integrate_face(mesh, face, [&](const Vec3& x) {
                        const auto v = plane_basis(mesh, x);
                        return v[a] * v[b];
                    });
            for (std::size_t j = 0; j < op.ids.size(); ++j)
                for (std::size_t d = 0; d < 3; ++d)
                    plane_load[op.ids[j]][d] += integrate_face(mesh, face, [&](const Vec3& x) {
                        return plane_basis(mesh, x)[d] * shape(op, j, x);
                    });
        }
        Vec3 rhs{};
        for (std::size_t i = 0; i < s.dofs.size(); ++i)
            rhs = rhs + plane_load[i] * s.values[3 * i + 2];
        out.top_plane = solve3(gram, rhs);
        double hi = -std::numeric_limits<double>::infinity(), lo = -hi;
        std::size_t imax = 0, imin = 0;
        for (auto i : top) {
            const double z =
                s.values[3 * i + 2] - dot(out.top_plane, plane_basis(mesh, s.dofs[i].point));
            if (z > hi) {
                hi = z;
                imax = i;
            }
            if (z < lo) {
                lo = z;
                imin = i;
            }
        }
        out.value[1] = hi - lo;
        out.warp_vertices = {s.dofs[imax].entity, s.dofs[imin].entity};
        out.warp_extrema = {hi, lo};
        out.derivative[1].resize(s.values.size());
        out.derivative[1][3 * imax + 2] += 1;
        out.derivative[1][3 * imin + 2] -= 1;
        const auto correction = solve3(
            gram, plane_basis(mesh, s.dofs[imax].point) - plane_basis(mesh, s.dofs[imin].point));
        for (std::size_t i = 0; i < s.dofs.size(); ++i)
            out.derivative[1][3 * i + 2] -= dot(plane_load[i], correction);
        out.interface_area.resize(mesh.faces.size());
        out.interface_traction_integral.resize(mesh.faces.size());
        out.interface_traction_x_integral.resize(mesh.faces.size());
        out.derivative[2].resize(s.values.size());
        double norm_squared = 0;
        for (std::size_t f = 0; f < mesh.faces.size(); ++f) {
            const auto& face = mesh.faces[f];
            if (face.owners.size() != 2 ||
                mesh.cells[face.owners[0]].material == mesh.cells[face.owners[1]].material)
                continue;
            const auto integrate = [&](const std::function<double(const Vec3&)>& fun) {
                if (!restriction)
                    return k2::integrate_face(mesh, face, fun);
                const auto value = restricted_interface_integral(mesh, face, *restriction, fun);
                if (!value)
                    throw std::runtime_error(value.error);
                return *value.value;
            };
            out.interface_area[f] = integrate([](const Vec3&) { return 1.; });
            const auto total = [&](const Vec3& x) {
                return (cell_traction(mesh, p, s, face.owners[0], x, face.normal) +
                        cell_traction(mesh, p, s, face.owners[1], x, face.normal)) *
                       .5;
            };
            for (std::size_t d = 0; d < 3; ++d)
                out.interface_traction_integral[f][d] =
                    integrate([&](const Vec3& x) { return total(x)[d]; });
            for (std::size_t j = 0; j < 3; ++j)
                for (std::size_t d = 0; d < 3; ++d)
                    out.interface_traction_x_integral[f][j][d] =
                        integrate([&](const Vec3& x) { return x[j] * total(x)[d]; });
            norm_squared += integrate([&](const Vec3& x) {
                const auto t = total(x);
                return dot(t, t);
            });
            const int ma = mesh.cells[face.owners[0]].material,
                      mb = mesh.cells[face.owners[1]].material;
            const bool touches =
                restriction && (ma == restriction->die_material || mb == restriction->die_material);
            const bool reverse = touches ? mb == restriction->die_material : ma > mb;
            const auto center =
                restriction
                    ? Vec3{restriction->center[0], restriction->center[1], restriction->bottom}
                    : (mesh.domain.lower + mesh.domain.upper) * .5;
            for (std::size_t d = 0; d < 3; ++d) {
                out.interface_force[d] +=
                    k2::integrate_face(mesh, face, [&](const Vec3& x) { return total(x)[d]; }) *
                    (reverse ? -1 : 1);
                out.interface_moment[d] +=
                    k2::integrate_face(
                        mesh, face, [&](const Vec3& x) { return cross(x - center, total(x))[d]; }) *
                    (reverse ? -1 : 1);
            }
            for (auto e : face.owners) {
                const auto& op = s.system->cells[e];
                for (std::size_t j = 0; j < 3 * op.ids.size(); ++j) {
                    const auto poly = basis_function(s, e, j);
                    const auto variation = [&](const Vec3& x) {
                        return traction(stress(p.materials.at(mesh.cells[e].material),
                                               {poly.gradient(x, 0),
                                                poly.gradient(x, 1),
                                                poly.gradient(x, 2)},
                                               0),
                                        face.normal) *
                               .5;
                    };
                    out.derivative[2][3 * op.ids[j / 3] + j % 3] +=
                        integrate([&](const Vec3& x) { return dot(total(x), variation(x)); });
                }
            }
        }
        out.value[2] = std::sqrt(std::max(0., norm_squared));
        if (out.value[2] > 0)
            for (auto& x : out.derivative[2])
                x /= out.value[2];
        for (double x : out.value)
            if (!std::isfinite(x))
                return {std::nullopt, "nonfinite quadratic QoI"};
        return {std::move(out), {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}
} // namespace chipcae::adapt::cutcell::k2
