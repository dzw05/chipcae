#include "chipcae/adapt/cutcell/vem2.hpp"
#include "common.hpp"

#include <algorithm>
#include <iomanip>

using namespace chipcae::adapt::cutcell;
namespace {
const Vec3 normal = Vec3{1, .2, .1} / norm(Vec3{1, .2, .1});
const Vec3 tangent = Vec3{-.2, 1, 0} / norm(Vec3{-.2, 1, 0});
const Vec3 second = cross(normal, tangent);
const double offset = .73 / norm(Vec3{1, .2, .1});
const Materials materials{{1, {2, 5, .23, 0}}, {2, {7, 13, .31, 0}}};
int material(const Vec3& x) {
    return dot(normal, x) <= offset ? 1 : 2;
}
double longitudinal(int m) {
    const auto& a = materials.at(m);
    return a.young * (1 - a.poisson) / ((1 + a.poisson) * (1 - 2 * a.poisson));
}
double heat(const Vec3& x, int m) {
    const double s = dot(normal, x) - offset, w = dot(tangent, x), v = dot(second, x);
    return 2 + w + .3 * w * w + .2 * v * v +
           s * (.7 + .4 * w + .2 * m * s) / materials.at(m).conductivity;
}
Vec3 displacement(const Vec3& x, int m) {
    const double s = dot(normal, x) - offset, w = dot(tangent, x);
    return normal * (s * (.7 + .4 * w + .2 * m * s) / longitudinal(m));
}
Vec3 heat_gradient(const Vec3& x, int m) {
    const double s = dot(normal, x) - offset, w = dot(tangent, x), v = dot(second, x);
    return tangent * (1 + .6 * w + .4 * s / materials.at(m).conductivity) + second * (.4 * v) +
           normal * ((.7 + .4 * w + .4 * m * s) / materials.at(m).conductivity);
}
Vec3 displacement_gradient(const Vec3& x, int m, std::size_t d) {
    const double s = dot(normal, x) - offset, w = dot(tangent, x);
    return (normal * (.7 + .4 * w + .4 * m * s) + tangent * (.4 * s)) *
           (normal[d] / longitudinal(m));
}
void check(const Mesh& mesh, bool elastic) {
    k2::Problem p;
    p.materials = materials;
    if (elastic)
        p.delta_temperature.resize(mesh.cells.size(), 0.);
    p.dirichlet = [=](const Vec3& x, std::size_t d) -> std::optional<double> {
        for (double a : x)
            if (std::abs(a) < 1e-12 || std::abs(a - 1) < 1e-12)
                return elastic ? displacement(x, material(x))[d] : heat(x, material(x));
        return std::nullopt;
    };
    p.source = [=](const Vec3&, int m) {
        if (!elastic)
            return Vec3{-materials.at(m).conductivity - .4 * m, 0, 0};
        const auto& a = materials.at(m);
        const double mu = a.young / (2 * (1 + a.poisson));
        const double lambda = a.young * a.poisson / ((1 + a.poisson) * (1 - 2 * a.poisson));
        return -normal * (.4 * m) - tangent * (.4 * (lambda + mu) / longitudinal(m));
    };
    const auto solution = elastic ? k2::solve_mechanics(mesh, p) : k2::solve_heat(mesh, p);
    test::require(bool(solution), solution.error.c_str());
    const auto& u = *solution.value;
    const std::size_t components = elastic ? 3 : 1;
    double error = 0, gradient_error = 0;
    for (std::size_t i = 0; i < u.dofs.size(); ++i) {
        const auto& dof = u.dofs[i];
        for (std::size_t d = 0; d < components; ++d) {
            const auto exact = [=](const Vec3& x) {
                return elastic ? displacement(x, material(x))[d] : heat(x, material(x));
            };
            double expected = exact(dof.point);
            if (dof.kind == k2::DofKind::FaceMean)
                expected = k2::integrate_face(mesh, mesh.faces[dof.entity], exact) /
                           mesh.faces[dof.entity].area;
            if (dof.kind == k2::DofKind::CellMean)
                expected =
                    k2::integrate_cell(mesh, dof.entity, exact) / mesh.cells[dof.entity].volume;
            error = std::max(error, std::abs(u.values[components * i + d] - expected));
        }
    }
    for (std::size_t e = 0; e < mesh.cells.size(); ++e)
        for (auto v : mesh.cells[e].vertices)
            for (std::size_t d = 0; d < components; ++d) {
                const auto& x = mesh.vertices[v];
                const int m = mesh.cells[e].material;
                const double value = elastic ? displacement(x, m)[d] : heat(x, m);
                const auto gradient =
                    elastic ? displacement_gradient(x, m, d) : heat_gradient(x, m);
                error = std::max(error, std::abs(u.cells[e].value(x, d) - value));
                gradient_error =
                    std::max(gradient_error, norm(u.cells[e].gradient(x, d) - gradient));
            }
    std::cout << "k2 two-material " << (elastic ? "elastic" : "heat")
              << " cells=" << mesh.cells.size() << " merged=" << mesh.merged_count
              << " free=" << u.free_dofs << " error=" << error
              << " gradient_error=" << gradient_error << " residual=" << u.relative_residual
              << '\n';
    test::require(error <= 1e-9 && gradient_error <= 1e-9,
                  "two-material P2 continuity and flux/traction patch");
}
} // namespace
int main() {
    try {
        Geometry g;
        g.regions = {{1, {{{1, .2, .1}, .73}}}, {2, {}}};
        const std::array<std::vector<double>, 3> seed{{{0, .5, 1}, {0, .5, 1}, {0, .5, 1}}};
        auto bg = Background::create({}, seed, 1000);
        test::require(bool(bg), bg.error.c_str());
        const Request split{bg.value->leaves().front().id, Split::Octree};
        test::require(bool(bg.value->refine({&split, 1})), "two-material hanging fixture");
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        test::require(mesh.value->merged_count > 0, "two-material fixture must merge");
        std::cout << std::setprecision(12);
        check(*mesh.value, false);
        check(*mesh.value, true);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
