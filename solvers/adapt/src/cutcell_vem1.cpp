#include "chipcae/adapt/cutcell/amg.hpp"
#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "chipcae/adapt/cutcell/vem1.hpp"
#include "cutcell_fine_operator.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <limits>
#include <numeric>
#include <set>

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell {
std::vector<double> face_weights(const Mesh& mesh, const Face& face) {
    const auto n = face.vertices.size();
    std::vector<Vec3> gradient(n);
    Vec3 origin{};
    for (auto v : face.vertices)
        origin = origin + mesh.vertices[v];
    origin = origin / static_cast<double>(n);
    for (std::size_t j = 0; j < n; ++j) {
        const auto b = (j + 1) % n;
        const auto g =
            cross(mesh.vertices[face.vertices[b]] - mesh.vertices[face.vertices[j]], face.normal) /
            (2 * face.area);
        gradient[j] = gradient[j] + g;
        gradient[b] = gradient[b] + g;
    }
    std::vector<double> weights(n);
    for (std::size_t j = 0; j < n; ++j)
        weights[j] =
            face.area * (1. / static_cast<double>(n) + dot(gradient[j], face.centroid - origin));
    return weights;
}
Result<std::vector<Projection>> projections(const Mesh& mesh) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::CellOperators);
    std::vector<Projection> output;
    output.reserve(mesh.cells.size());
    for (const auto& c : mesh.cells) {
        const auto n = c.vertices.size();
        if (n < 4 || !(c.volume > 0))
            return {std::nullopt, "invalid VEM cell"};
        Projection p;
        p.gradients.resize(n);
        p.integral.resize(n);
        p.remainder = Matrix(n, n);
        for (auto v : c.vertices)
            p.origin = p.origin + mesh.vertices[v];
        p.origin = p.origin / static_cast<double>(n);
        for (const auto ref : c.faces) {
            const auto& f = mesh.faces[ref.face];
            const auto weights = face_weights(mesh, f);
            for (std::size_t j = 0; j < f.vertices.size(); ++j) {
                const auto it =
                    std::lower_bound(c.vertices.begin(), c.vertices.end(), f.vertices[j]);
                const auto k = static_cast<std::size_t>(it - c.vertices.begin());
                p.gradients[k] = p.gradients[k] + f.normal * (ref.sign * weights[j] / c.volume);
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            p.integral[i] = c.volume * (1. / static_cast<double>(n) +
                                        dot(p.gradients[i], c.centroid - p.origin));
            for (std::size_t j = 0; j < n; ++j)
                p.remainder(i, j) = (i == j ? 1. : 0.) - 1. / static_cast<double>(n) -
                                    dot(p.gradients[j], mesh.vertices[c.vertices[i]] - p.origin);
        }
        output.push_back(std::move(p));
    }
    return {std::move(output), {}};
}
namespace {
std::array<double, 6> strain_column(const Vec3& g, std::size_t d) {
    if (d == 0)
        return {g[0], 0, 0, g[1], 0, g[2]};
    if (d == 1)
        return {0, g[1], 0, g[0], g[2], 0};
    return {0, 0, g[2], 0, g[1], g[0]};
}
std::array<double, 6> constitutive(const Material& m, const std::array<double, 6>& e) {
    const double mu = m.young / (2 * (1 + m.poisson));
    const double lambda = m.young * m.poisson / ((1 + m.poisson) * (1 - 2 * m.poisson));
    const double tr = e[0] + e[1] + e[2];
    return {lambda * tr + 2 * mu * e[0],
            lambda * tr + 2 * mu * e[1],
            lambda * tr + 2 * mu * e[2],
            mu * e[3],
            mu * e[4],
            mu * e[5]};
}
bool valid(const Material& m) {
    return std::isfinite(m.conductivity) && m.conductivity > 0 && std::isfinite(m.young) &&
           m.young > 0 && std::isfinite(m.poisson) && m.poisson > -1 && m.poisson < .5 &&
           std::isfinite(m.expansion);
}
struct Local {
    Matrix matrix;
    Matrix stabilization;
    std::vector<double> thermal;
};
Local local_matrix(
    const Cell& cell, const Projection& p, const Material& m, std::size_t components, double dt) {
    const auto n = cell.vertices.size(), nd = n * components;
    Local local{Matrix(nd, nd), Matrix(n, n), std::vector<double>(nd)};
    const auto thermal =
        constitutive(m, {m.expansion * dt, m.expansion * dt, m.expansion * dt, 0, 0, 0});
    double trace = 0;
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t a = 0; a < components; ++a) {
            const auto bi = strain_column(p.gradients[i], a);
            if (components == 3)
                local.thermal[3 * i + a] =
                    cell.volume * std::inner_product(bi.begin(), bi.end(), thermal.begin(), 0.);
            for (std::size_t j = 0; j < n; ++j)
                for (std::size_t b = 0; b < components; ++b) {
                    double value = 0;
                    if (components == 1)
                        value = m.conductivity * cell.volume * dot(p.gradients[i], p.gradients[j]);
                    else {
                        const auto cb = constitutive(m, strain_column(p.gradients[j], b));
                        value =
                            cell.volume * std::inner_product(bi.begin(), bi.end(), cb.begin(), 0.);
                    }
                    local.matrix(components * i + a, components * j + b) = value;
                    if (i == j && a == b)
                        trace += value;
                }
        }
    const double scale = trace / static_cast<double>(nd);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            double value = 0;
            for (std::size_t k = 0; k < n; ++k)
                value += p.remainder(k, i) * p.remainder(k, j);
            local.stabilization(i, j) = scale * value;
            for (std::size_t d = 0; d < components; ++d)
                local.matrix(components * i + d, components * j + d) += scale * value;
        }
    return local;
}
Result<Solution> solve(const Mesh& mesh,
                       const Materials& materials,
                       const Constraint& constraint,
                       const std::function<Vec3(const Vec3&, int)>& body,
                       const std::function<Vec3(const Vec3&, const Vec3&, int)>& neumann,
                       std::span<const double> dt,
                       std::size_t components,
                       std::span<const double> initial) {
    cutcell_memory::MemScope memory_scope(components == 1
                                              ? cutcell_memory::MemCategory::HeatMatrix
                                              : cutcell_memory::MemCategory::MechanicsCsr);
    const auto np = mesh.vertices.size(), nd = np * components;
    const auto pure = validate_material_cells(mesh);
    if (!pure)
        return {std::nullopt, pure.error};
    if (!constraint || (!initial.empty() && initial.size() != nd) ||
        (components == 3 && dt.size() != mesh.cells.size()))
        return {std::nullopt, "missing constraints or invalid thermal/initial field dimensions"};
    for (const auto& c : mesh.cells) {
        const auto it = materials.find(c.material);
        if (it == materials.end() || !valid(it->second))
            return {std::nullopt, "missing or nonphysical material"};
    }
    const auto projected = projections(mesh);
    if (!projected)
        return {std::nullopt, projected.error};
    Solution solution;
    solution.projection = *projected.value;
    solution.stabilization.resize(mesh.cells.size());
    std::vector<bool> active(np);
    for (const auto& c : mesh.cells)
        for (auto v : c.vertices)
            active[v] = true;
    const auto absent = std::numeric_limits<std::size_t>::max();
    std::vector<std::size_t> to_free(nd, absent);
    std::vector<double> values(nd);
    std::size_t fixed = 0;
    for (std::size_t v = 0; v < np; ++v)
        if (active[v])
            for (std::size_t d = 0; d < components; ++d) {
                const auto g = constraint(v, mesh.vertices[v], d);
                if (g) {
                    if (!std::isfinite(*g))
                        return {std::nullopt, "nonfinite Dirichlet value"};
                    values[components * v + d] = *g;
                    ++fixed;
                } else {
                    to_free[components * v + d] = solution.free_dofs.size();
                    solution.free_dofs.push_back(components * v + d);
                }
            }
    if (fixed < (components == 1 ? 1U : 6U))
        return {std::nullopt, "insufficient essential constraints"};
    std::vector<std::map<std::size_t, double>> rows(solution.free_dofs.size());
    std::vector<double> rhs(rows.size());
    const auto add_load = [&](std::size_t dof, double f) {
        if (to_free[dof] != absent)
            rhs[to_free[dof]] += f;
    };
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& c = mesh.cells[e];
        const auto& p = solution.projection[e];
        const auto& m = materials.at(c.material);
        const double temperature = components == 3 ? dt[e] : 0;
        if (!std::isfinite(temperature))
            return {std::nullopt, "nonfinite cell temperature"};
        const auto local = local_matrix(c, p, m, components, temperature);
        const Vec3 f = body ? body(c.centroid, c.material) : Vec3{};
        if (!std::isfinite(norm(f)))
            return {std::nullopt, "nonfinite source"};
        for (std::size_t i = 0; i < c.vertices.size(); ++i)
            for (std::size_t a = 0; a < components; ++a) {
                const auto full = components * c.vertices[i] + a, row = to_free[full];
                add_load(full, p.integral[i] * f[a] + local.thermal[components * i + a]);
                if (row == absent)
                    continue;
                for (std::size_t j = 0; j < c.vertices.size(); ++j)
                    for (std::size_t b = 0; b < components; ++b) {
                        const auto column = components * c.vertices[j] + b;
                        const double k = local.matrix(components * i + a, components * j + b);
                        if (to_free[column] == absent)
                            rhs[row] -= k * values[column];
                        else
                            rows[row][to_free[column]] += k;
                    }
            }
    }
    if (neumann)
        for (const auto& f : mesh.faces)
            if (f.owners.size() == 1) {
                const auto force = neumann(f.centroid, f.normal, mesh.cells[f.owners[0]].material);
                if (!std::isfinite(norm(force)))
                    return {std::nullopt, "nonfinite natural boundary data"};
                const auto weights = face_weights(mesh, f);
                for (std::size_t i = 0; i < f.vertices.size(); ++i)
                    for (std::size_t d = 0; d < components; ++d)
                        add_load(components * f.vertices[i] + d, weights[i] * force[d]);
            }
    solution.matrix.offsets.push_back(0);
    for (const auto& row : rows) {
        for (const auto& [j, k] : row) {
            solution.matrix.columns.push_back(j);
            solution.matrix.values.push_back(k);
        }
        solution.matrix.offsets.push_back(solution.matrix.values.size());
    }
    // Geometry-only coarse fields address the low-energy modes of scalar
    // diffusion and 3-D thin-package elasticity. The balanced correction is
    // solely a preconditioner; all original free DOFs and residual checks remain.
    auto& modes = solution.matrix.coarse_modes;
    modes.assign(components == 1 ? 4 : 9, std::vector<double>(solution.free_dofs.size()));
    const auto center = (mesh.domain.lower + mesh.domain.upper) * .5;
    const double length = norm(mesh.domain.upper - mesh.domain.lower);
    for (std::size_t i = 0; i < solution.free_dofs.size(); ++i) {
        const auto full = solution.free_dofs[i], vertex = full / components, d = full % components;
        const auto x = (mesh.vertices[vertex] - center) / length;
        if (components == 1) {
            modes[0][i] = 1;
            for (std::size_t j = 0; j < 3; ++j)
                modes[j + 1][i] = x[j];
        } else {
            modes[d][i] = 1;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                Vec3 unit{};
                unit[axis] = 1;
                modes[3 + axis][i] = cross(unit, x)[d];
            }
            // Kirchhoff bending fields: zero transverse shear, small in-plane
            // strain proportional to thickness; coefficients are not load-fitted.
            modes[6][i] = d == 0 ? -2 * x[2] * x[0] : d == 2 ? x[0] * x[0] : 0;
            modes[7][i] = d == 1 ? -2 * x[2] * x[1] : d == 2 ? x[1] * x[1] : 0;
            modes[8][i] = d == 0 ? -x[2] * x[1] : d == 1 ? -x[2] * x[0] : x[0] * x[1];
        }
    }
    solution.rhs = rhs;
    std::vector<double> warm(rows.size());
    if (!initial.empty())
        for (std::size_t i = 0; i < warm.size(); ++i)
            warm[i] = initial[solution.free_dofs[i]];
    const auto solved = amg_cg(
        solution.matrix, rhs, amg_space(mesh.vertices, solution.free_dofs, components), warm);
    if (!solved)
        return {std::nullopt, solved.error};
    solution.solver_stats = *solved.value;
    solution.iterations = solved.value->iterations;
    solution.relative_residual = solved.value->relative_residual;
    for (std::size_t i = 0; i < solution.free_dofs.size(); ++i)
        values[solution.free_dofs[i]] = static_cast<double>(solved.value->x[i]);
    solution.field = project_field(mesh, solution.projection, values, components);
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& c = mesh.cells[e];
        const auto& p = solution.projection[e];
        const auto local = local_matrix(c, p, materials.at(c.material), components, 0);
        // Evaluate R u first, avoiding cancellation of u^T S u on exact affine fields.
        double residual = 0;
        for (std::size_t i = 0; i < c.vertices.size(); ++i)
            for (std::size_t d = 0; d < components; ++d) {
                double r = 0;
                for (std::size_t j = 0; j < c.vertices.size(); ++j)
                    r += p.remainder(i, j) * values[components * c.vertices[j] + d];
                residual += r * r;
            }
        double trace = 0;
        for (std::size_t i = 0; i < c.vertices.size(); ++i)
            for (std::size_t d = 0; d < components; ++d)
                trace += local.matrix(components * i + d, components * i + d) -
                         local.stabilization(i, i);
        solution.stabilization[e] =
            residual * trace / static_cast<double>(components * c.vertices.size());
    }
    return {std::move(solution), {}};
}
} // namespace
std::array<double, 6> stress(const Material& m, const std::array<Vec3, 3>& g, double dt) {
    return constitutive(m,
                        {g[0][0] - m.expansion * dt,
                         g[1][1] - m.expansion * dt,
                         g[2][2] - m.expansion * dt,
                         g[0][1] + g[1][0],
                         g[1][2] + g[2][1],
                         g[0][2] + g[2][0]});
}
Vec3 traction(const std::array<double, 6>& s, const Vec3& n) {
    return {s[0] * n[0] + s[3] * n[1] + s[5] * n[2],
            s[3] * n[0] + s[1] * n[1] + s[4] * n[2],
            s[5] * n[0] + s[4] * n[1] + s[2] * n[2]};
}
Result<Solution>
solve_heat(const Mesh& mesh, const HeatProblem& p, std::span<const double> initial) {
    return solve(
        mesh,
        p.materials,
        p.dirichlet,
        [&](const Vec3& x, int m) { return Vec3{p.source ? p.source(x, m) : 0, 0, 0}; },
        [&](const Vec3& x, const Vec3& n, int m) {
            return Vec3{p.neumann ? p.neumann(x, n, m) : 0, 0, 0};
        },
        {},
        1,
        initial);
}
Result<Solution>
solve_mechanics(const Mesh& mesh, const MechanicsProblem& p, std::span<const double> initial) {
    if (!p.temperature_gradient.empty() && p.temperature_gradient.size() != mesh.cells.size())
        return {std::nullopt, "temperature gradient dimension mismatch"};
    for (const auto& g : p.temperature_gradient)
        if (!std::isfinite(norm(g)))
            return {std::nullopt, "nonfinite temperature gradient"};
    // The k1 strain projection is constant: integrating the actual affine heat
    // projection is exactly its volume-centroid value times the cell volume.
    return solve(
        mesh, p.materials, p.dirichlet, p.body_force, p.neumann, p.delta_temperature, 3, initial);
}
double
temperature_value(const Mesh& mesh, const MechanicsProblem& p, std::size_t e, const Vec3& x) {
    return p.delta_temperature.at(e) +
           (p.temperature_gradient.empty()
                ? 0.
                : dot(p.temperature_gradient.at(e), x - mesh.cells.at(e).centroid));
}
Result<bool>
set_temperature(const Mesh& mesh, const Solution& heat, double reference, MechanicsProblem& p) {
    if (heat.field.components != 1 || heat.projection.size() != mesh.cells.size() ||
        heat.field.gradient[0].size() != mesh.cells.size() || !std::isfinite(reference))
        return {std::nullopt, "invalid affine heat field for thermal load"};
    p.delta_temperature.resize(mesh.cells.size());
    p.temperature_gradient = heat.field.gradient[0];
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        p.delta_temperature[e] =
            heat.field.value(e, heat.projection[e], mesh.cells[e].centroid) - reference;
        if (!std::isfinite(p.delta_temperature[e]) ||
            !std::isfinite(norm(p.temperature_gradient[e])))
            return {std::nullopt, "nonfinite affine heat field for thermal load"};
    }
    return {true, {}};
}
Field project_field(const Mesh& mesh,
                    const std::vector<Projection>& projection,
                    std::span<const double> values,
                    std::size_t components) {
    Field f;
    f.components = components;
    f.nodal.assign(values.begin(), values.end());
    f.mean.resize(mesh.cells.size());
    for (std::size_t d = 0; d < components; ++d)
        f.gradient[d].resize(mesh.cells.size());
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& c = mesh.cells[e];
        for (std::size_t i = 0; i < c.vertices.size(); ++i)
            for (std::size_t d = 0; d < components; ++d) {
                const double u = values[components * c.vertices[i] + d];
                f.mean[e][d] += u / static_cast<double>(c.vertices.size());
                f.gradient[d][e] = f.gradient[d][e] + projection[e].gradients[i] * u;
            }
    }
    return f;
}
double
Field::value(std::size_t cell, const Projection& p, const Vec3& x, std::size_t component) const {
    if (quadratic)
        return quadratic->cells[cell].value(x, component);
    return mean[cell][component] + dot(gradient[component][cell], x - p.origin);
}
Result<Field>
solve_adjoint(const Mesh& mesh, const Solution& primal, std::span<const double> load) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::DwrDual);
    if (primal.field.quadratic) {
        auto z = k2::solve_adjoint(*primal.field.quadratic, load);
        if (!z)
            return {std::nullopt, z.error};
        return {k2::vertex_field(mesh, std::make_shared<k2::Solution>(std::move(*z.value))), {}};
    }
    if (load.size() != primal.field.nodal.size())
        return {std::nullopt, "adjoint load dimension mismatch"};
    std::vector<double> b(primal.free_dofs.size());
    for (std::size_t i = 0; i < b.size(); ++i)
        b[i] = load[primal.free_dofs[i]];
    const auto z = amg_cg(
        primal.matrix, b, amg_space(mesh.vertices, primal.free_dofs, primal.field.components));
    if (!z)
        return {std::nullopt, z.error};
    std::vector<double> full(load.size());
    for (std::size_t i = 0; i < b.size(); ++i)
        full[primal.free_dofs[i]] = static_cast<double>(z.value->x[i]);
    return {project_field(mesh, primal.projection, full, primal.field.components), {}};
}
std::vector<bool> boundary_vertices(const Mesh& mesh) {
    std::vector<bool> boundary(mesh.vertices.size());
    for (const auto& f : mesh.faces)
        if (f.owners.size() == 1)
            for (auto v : f.vertices)
                boundary[v] = true;
    return boundary;
}
Constraint rigid_constraints(const Mesh& mesh) {
    const auto lo = mesh.domain.lower, hi = mesh.domain.upper;
    const double tolerance = 1e-12 * norm(hi - lo);
    return [lo, hi, tolerance](std::size_t, const Vec3& x, std::size_t d) -> std::optional<double> {
        if (norm(x - lo) < tolerance ||
            (norm(x - Vec3{hi[0], lo[1], lo[2]}) < tolerance && d > 0) ||
            (norm(x - Vec3{lo[0], hi[1], lo[2]}) < tolerance && d == 2))
            return 0.;
        return std::nullopt;
    };
}
Result<std::vector<double>> transfer(const Mesh& old, const Solution& field, const Mesh& next) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::TransferHistory);
    if (field.field.quadratic)
        return k2::transfer_state(old, *field.field.quadratic, next);
    std::vector<double> values(next.vertices.size() * field.field.components);
    const double tolerance = 1e-11 * norm(old.domain.upper - old.domain.lower);
    // Traverse the old background hierarchy, then test retained convex pieces in the
    // located leaves. Closed leaf queries keep every candidate at hanging boundaries.
    std::vector<std::size_t> owner(old.pieces.size());
    std::map<std::uint64_t, std::vector<std::size_t>> leaf_pieces;
    for (std::size_t p = 0; p < old.pieces.size(); ++p)
        leaf_pieces[old.pieces[p].leaf].push_back(p);
    for (std::size_t c = 0; c < old.cells.size(); ++c)
        for (auto p : old.cells[c].pieces)
            owner[p] = c;
    struct Bounds {
        Box box;
    };
    std::vector<Bounds> bounds(old.pieces.size());
    for (std::size_t p = 0; p < old.pieces.size(); ++p) {
        auto& b = bounds[p].box;
        b.lower.fill(std::numeric_limits<double>::infinity());
        b.upper = -b.lower;
        for (const auto& f : old.pieces[p].polygons)
            for (auto v : f)
                for (std::size_t d = 0; d < 3; ++d) {
                    b.lower[d] = std::min(b.lower[d], old.vertices[v][d]);
                    b.upper[d] = std::max(b.upper[d], old.vertices[v][d]);
                }
    }
    for (std::size_t v = 0; v < next.vertices.size(); ++v) {
        const auto& x = next.vertices[v];
        std::optional<std::size_t> found;
        const auto located = old.background.locate(x, tolerance);
        if (!located)
            return {std::nullopt, located.error};
        std::vector<std::size_t> candidates;
        for (auto leaf : *located.value) {
            const auto it = leaf_pieces.find(leaf);
            if (it != leaf_pieces.end())
                candidates.insert(candidates.end(), it->second.begin(), it->second.end());
        }
        // Retain piece order at an interface so the warm start is deterministic.
        std::sort(candidates.begin(), candidates.end());
        for (auto p : candidates) {
            if (found)
                break;
            bool inside = true;
            const auto& box = bounds[p].box;
            for (std::size_t d = 0; d < 3; ++d)
                inside =
                    inside && x[d] >= box.lower[d] - tolerance && x[d] <= box.upper[d] + tolerance;
            if (!inside)
                continue;
            for (const auto& polygon : old.pieces[p].polygons) {
                Vec3 n{};
                const auto& a = old.vertices[polygon[0]];
                for (std::size_t j = 1; j + 1 < polygon.size(); ++j)
                    n = n + cross(old.vertices[polygon[j]] - a, old.vertices[polygon[j + 1]] - a);
                if (dot(n, x - a) > tolerance * norm(n)) {
                    inside = false;
                    break;
                }
            }
            if (inside)
                found = owner[p];
        }
        if (!found)
            return {std::nullopt, "new vertex could not be located in old cut mesh"};
        for (std::size_t d = 0; d < field.field.components; ++d)
            values[field.field.components * v + d] =
                field.field.value(*found, field.projection[*found], x, d);
    }
    return {std::move(values), {}};
}
} // namespace chipcae::adapt::cutcell

namespace chipcae::adapt::cutcell::detail {
Matrix heat_stabilization_matrix(const Mesh& mesh,
                                 std::size_t cell,
                                 const Projection& projection,
                                 const Material& material) {
    return local_matrix(mesh.cells.at(cell), projection, material, 1, 0).stabilization;
}
} // namespace chipcae::adapt::cutcell::detail
