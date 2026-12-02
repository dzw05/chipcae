#include "chipcae/adapt/cutcell/amg.hpp"
#include "chipcae/adapt/cutcell/indicators.hpp"
#include "chipcae/adapt/cutcell/vem2.hpp"

#include <algorithm>
#include <limits>
#include <numeric>
#include <queue>

namespace chipcae::adapt::cutcell {
namespace {
Result<BalanceReport>
balance(const Mesh& mesh,
        const Solution& solution,
        const Constraint& essential,
        const std::function<Vec3(std::size_t, const Vec3&, const Vec3&)>& constitutive,
        const std::function<Vec3(const Vec3&, int)>& source,
        const std::function<Vec3(const Vec3&, const Vec3&, int)>& neumann) {
    const auto nc = mesh.cells.size(), nf = mesh.faces.size(),
               components = solution.field.components;
    BalanceReport out;
    out.face_flux.resize(nf);
    out.cell_squared = solution.stabilization;
    std::vector<Vec3> body(nc), residual(nc);
    std::vector<std::array<bool, 3>> absorb(nf);
    std::vector<double> weight(nf);
    std::vector<std::vector<std::size_t>> graph(nc);
    for (std::size_t e = 0; e < nc; ++e) {
        const auto& c = mesh.cells[e];
        body[e] = (source ? source(c.centroid, c.material) : Vec3{}) * c.volume;
        residual[e] = body[e];
    }
    double scale = 0;
    for (std::size_t f = 0; f < nf; ++f) {
        const auto& face = mesh.faces[f];
        auto flux = constitutive(face.owners[0], face.normal, face.centroid);
        if (face.owners.size() == 2) {
            flux = (flux + constitutive(face.owners[1], face.normal, face.centroid)) * .5;
            graph[face.owners[0]].push_back(face.owners[1]);
            graph[face.owners[1]].push_back(face.owners[0]);
        } else {
            const auto prescribed =
                neumann ? neumann(face.centroid, face.normal, mesh.cells[face.owners[0]].material)
                        : Vec3{};
            for (std::size_t d = 0; d < components; ++d) {
                bool fixed = true;
                for (auto v : face.vertices)
                    fixed = fixed && bool(essential(v, mesh.vertices[v], d));
                absorb[f][d] = fixed;
                if (!fixed)
                    flux[d] = prescribed[d];
            }
        }
        out.face_flux[f] = flux * face.area;
        weight[f] = std::sqrt(face.area);
        residual[face.owners[0]] = residual[face.owners[0]] + out.face_flux[f];
        if (face.owners.size() == 2)
            residual[face.owners[1]] = residual[face.owners[1]] - out.face_flux[f];
    }
    for (std::size_t d = 0; d < components; ++d) {
        std::vector<bool> visited(nc), anchor(nc), has_absorb(nc);
        for (std::size_t f = 0; f < nf; ++f)
            if (absorb[f][d])
                has_absorb[mesh.faces[f].owners[0]] = true;
        for (std::size_t start = 0; start < nc; ++start)
            if (!visited[start]) {
                std::queue<std::size_t> queue;
                queue.push(start);
                visited[start] = true;
                bool absorbed = false;
                while (!queue.empty()) {
                    const auto e = queue.front();
                    queue.pop();
                    absorbed = absorbed || has_absorb[e];
                    for (auto other : graph[e])
                        if (!visited[other]) {
                            visited[other] = true;
                            queue.push(other);
                        }
                }
                if (!absorbed)
                    anchor[start] = true; // compatible pure-Neumann graph: fix its constant gauge
            }
        std::vector<Triplet> entries;
        std::vector<double> rhs(nc);
        for (std::size_t e = 0; e < nc; ++e)
            if (anchor[e])
                entries.push_back({e, e, 1});
            else
                rhs[e] = residual[e][d];
        for (std::size_t f = 0; f < nf; ++f) {
            const auto& owners = mesh.faces[f].owners;
            const auto a = owners[0];
            const double w = weight[f];
            if (owners.size() == 2) {
                const auto b = owners[1];
                if (!anchor[a]) {
                    entries.push_back({a, a, w});
                    if (!anchor[b])
                        entries.push_back({a, b, -w});
                }
                if (!anchor[b]) {
                    entries.push_back({b, b, w});
                    if (!anchor[a])
                        entries.push_back({b, a, -w});
                }
            } else if (absorb[f][d] && !anchor[a])
                entries.push_back({a, a, w});
        }
        const auto laplacian = compress(nc, std::move(entries));
        AmgSpace constant;
        constant.node.resize(nc);
        std::iota(constant.node.begin(), constant.node.end(), 0);
        constant.modes.assign(1, std::vector<double>(nc, 1));
        const auto solved = amg_cg(laplacian, rhs, constant, {}, 1e-14);
        if (!solved)
            return {std::nullopt, "face balance graph: " + solved.error};
        for (std::size_t f = 0; f < nf; ++f) {
            const auto& owners = mesh.faces[f].owners;
            if (owners.size() == 2 || absorb[f][d]) {
                const double difference =
                    static_cast<double>(solved.value->x[owners[0]] -
                                        (owners.size() == 2 ? solved.value->x[owners[1]] : 0.));
                out.face_flux[f][d] -= weight[f] * difference;
            }
        }
    }
    for (std::size_t e = 0; e < nc; ++e) {
        auto r = body[e];
        Vec3 moment{};
        double local_scale = norm(body[e]);
        for (const auto ref : mesh.cells[e].faces) {
            const auto& f = mesh.faces[ref.face];
            const auto force = out.face_flux[ref.face] * ref.sign;
            r = r + force;
            local_scale += norm(force);
            if (components == 3)
                moment = moment + cross(f.centroid - mesh.cells[e].centroid, force);
        }
        scale = std::max(scale, local_scale);
        out.maximum_relative_residual = std::max(out.maximum_relative_residual, norm(r));
        out.maximum_moment_defect = std::max(out.maximum_moment_defect, norm(moment));
    }
    out.maximum_relative_residual /= std::max(scale, std::numeric_limits<double>::min());
    if (out.maximum_relative_residual > 1e-10)
        return {std::nullopt, "face equilibration failed cell balance/Neumann compatibility"};
    return {std::move(out), {}};
}
double compliance(const Material& m, const Vec3& n, const Vec3& t) {
    const double mu = m.young / (2 * (1 + m.poisson));
    const double lambda = m.young * m.poisson / ((1 + m.poisson) * (1 - 2 * m.poisson));
    const double tn = dot(t, n);
    return std::max(0., (dot(t, t) - tn * tn) / mu + tn * tn / (lambda + 2 * mu));
}
} // namespace
Result<BalanceReport> heat_balance(const Mesh& mesh, const HeatProblem& p, const Solution& s) {
    const auto flux = [&](std::size_t e, const Vec3& n, const Vec3&) {
        return Vec3{p.materials.at(mesh.cells[e].material).conductivity *
                        dot(s.field.gradient[0][e], n),
                    0,
                    0};
    };
    auto report = balance(
        mesh,
        s,
        p.dirichlet,
        flux,
        [&](const Vec3& x, int m) { return Vec3{p.source ? p.source(x, m) : 0, 0, 0}; },
        [&](const Vec3& x, const Vec3& n, int m) {
            return Vec3{p.neumann ? p.neumann(x, n, m) : 0, 0, 0};
        });
    if (!report)
        return report;
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const double k = p.materials.at(mesh.cells[e].material).conductivity;
        for (const auto ref : mesh.cells[e].faces) {
            const auto& f = mesh.faces[ref.face];
            const double defect =
                report.value->face_flux[ref.face][0] / f.area - flux(e, f.normal, f.centroid)[0];
            report.value->cell_squared[e] += std::sqrt(f.area) / f.area * defect * defect / k;
        }
    }
    report.value->energy_estimate = std::sqrt(
        std::accumulate(report.value->cell_squared.begin(), report.value->cell_squared.end(), 0.));
    return report;
}
Result<BalanceReport>
mechanics_balance(const Mesh& mesh, const MechanicsProblem& p, const Solution& s) {
    const auto flux = [&](std::size_t e, const Vec3& n, const Vec3& x) {
        if (s.field.quadratic) {
            const auto& poly = s.field.quadratic->cells[e];
            return traction(stress(p.materials.at(mesh.cells[e].material),
                                   {poly.gradient(x, 0), poly.gradient(x, 1), poly.gradient(x, 2)},
                                   temperature_value(mesh, p, e, x)),
                            n);
        }
        return traction(
            stress(p.materials.at(mesh.cells[e].material),
                   {s.field.gradient[0][e], s.field.gradient[1][e], s.field.gradient[2][e]},
                   temperature_value(mesh, p, e, x)),
            n);
    };
    auto report = balance(mesh, s, p.dirichlet, flux, p.body_force, p.neumann);
    if (!report)
        return report;
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& m = p.materials.at(mesh.cells[e].material);
        for (const auto ref : mesh.cells[e].faces) {
            const auto& f = mesh.faces[ref.face];
            const auto defect =
                report.value->face_flux[ref.face] / f.area - flux(e, f.normal, f.centroid);
            report.value->cell_squared[e] +=
                std::sqrt(f.area) * f.area * compliance(m, f.normal, defect);
            if (f.owners.size() == 2) {
                const auto other = f.owners[0] == e ? f.owners[1] : f.owners[0];
                // A cellwise temperature jump represents the unresolved thermal body load.
                const double jump = temperature_value(mesh, p, other, f.centroid) -
                                    temperature_value(mesh, p, e, f.centroid);
                const auto thermal = traction(stress(m, {}, jump), f.normal);
                report.value->cell_squared[e] +=
                    std::sqrt(f.area) * f.area * compliance(m, f.normal, thermal);
            }
        }
    }
    report.value->energy_estimate = std::sqrt(
        std::accumulate(report.value->cell_squared.begin(), report.value->cell_squared.end(), 0.));
    return report;
}
} // namespace chipcae::adapt::cutcell
