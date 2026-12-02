#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <iomanip>
using namespace package_study;
namespace {
double exact(const Vec3& x) {
    const double X = (x[0] + .005) / .01, Y = (x[1] + .005) / .01;
    return 1e-7 * (X * X + .4 * X * Y + .6 * Y * Y + 3 + 2 * X - Y);
}
} // namespace
int main() {
    try {
        Fixture f;
        const Request split{f.background.leaves().back().id, Split::Octree};
        test::require(bool(f.background.refine({&split, 1})), "hanging package top fixture");
        const auto built = build_mesh(f.background, f.geometry);
        test::require(bool(built), built.error.c_str());
        const auto& mesh = *built.value;
        test::require(mesh.merged_count > 0, "merged package QoI fixture");
        MechanicsProblem p;
        p.materials = {{1, {1, 2, 0, 0}}, {2, {1, 2, 0, 0}}, {3, {1, 2, 0, 0}}};
        p.delta_temperature.assign(mesh.cells.size(), 0);
        p.dirichlet = [](std::size_t, const Vec3& x, std::size_t d) -> std::optional<double> {
            if (std::abs(std::abs(x[0]) - .005) < 1e-14 ||
                std::abs(std::abs(x[1]) - .005) < 1e-14 || std::abs(x[2]) < 1e-14 ||
                std::abs(x[2] - .0012) < 1e-14)
                return d == 2 ? exact(x) : 0.;
            return std::nullopt;
        };
        // mu=1, -mu*lap(u_z)=-.0032 (SI coordinates).
        p.body_force = [](const Vec3&, int) { return Vec3{0, 0, -.0032}; };
        const auto s = k2::mechanics_state(mesh, p);
        test::require(bool(s), s.error.c_str());
        Solution heat;
        heat.field.nodal.assign(mesh.vertices.size(), 293.15);
        const auto q = quantities(mesh, f.heat, p, heat, *s.value, 293.15);
        test::require(bool(q), q.error.c_str());
        // Exact square integrals: Pi_plane=(79/30,16/5,-1/5)*1e-7.
        const Vec3 plane{79e-7 / 30, 3.2e-7, -.2e-7};
        const auto& u = *s.value->field.quadratic;
        double point_error = 0, trace_error = 0;
        for (std::size_t i = 0; i < u.dofs.size(); ++i)
            if (u.dofs[i].kind == k2::DofKind::Vertex ||
                u.dofs[i].kind == k2::DofKind::EdgeMidpoint)
                point_error =
                    std::max(point_error, std::abs(u.values[3 * i + 2] - exact(u.dofs[i].point)));
        double low = 1, high = -1;
        // Sample each triangular fan including boundary/interior stationary point.
        for (std::size_t fi = 0; fi < mesh.faces.size(); ++fi) {
            const auto& face = mesh.faces[fi];
            if (face.owners.size() != 1 || std::abs(face.centroid[2] - .0012) > 1e-14)
                continue;
            for (std::size_t j = 1; j + 1 < face.vertices.size(); ++j)
                for (unsigned a = 0; a <= 20; ++a)
                    for (unsigned b = 0; b + a <= 20; ++b) {
                        const auto x = mesh.vertices[face.vertices[0]] * (1 - double(a + b) / 20) +
                                       mesh.vertices[face.vertices[j]] * (double(a) / 20) +
                                       mesh.vertices[face.vertices[j + 1]] * (double(b) / 20);
                        const auto value = k2::face_value(u.system->faces[fi], u.values, x, 3, 2);
                        trace_error = std::max(trace_error, std::abs(value - exact(x)));
                        const Vec3 basis{1, (x[0] + .005) / .01, (x[1] + .005) / .01};
                        const double residual = value - dot(q.value->top_plane, basis);
                        low = std::min(low, residual);
                        high = std::max(high, residual);
                    }
        }
        std::cout << std::setprecision(15) << "package_P2_QoI cells=" << mesh.cells.size()
                  << " merges=" << mesh.merged_count << " DOF=" << u.free_dofs
                  << " plane_relative_error=" << norm(q.value->top_plane - plane) / 1e-7
                  << " PV_vertex=" << q.value->value[1] << " PV_sampled=" << high - low
                  << " PV_analytic=5e-8 point_error=" << point_error
                  << " trace_error=" << trace_error << std::endl;
        test::require(norm(q.value->top_plane - plane) < 1e-17, "analytic package P2 plane");
        test::require(std::abs(q.value->value[1] - 5e-8) < 1e-17, "analytic package vertex PV");
        test::require(std::abs(high - low - 5e-8) < 1e-17, "analytic package sampled PV");
        test::require(point_error < 1e-17 && trace_error < 1e-17,
                      "P2 vertex/midpoint/face consistency");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
