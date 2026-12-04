#include "chipcae/adapt/cutcell/quadrature.hpp"
#include "chipcae/adapt/cutcell/vem2.hpp"
#include "chipcae/adapt/stop.hpp"
#include "common.hpp"

#include <chrono>
#include <iomanip>

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
namespace {
Vec3 patch(const Vec3& x) {
    return {x[0] * x[0] + .2 * x[1] * x[2] + .3 * x[0],
            .7 * x[1] * x[1] + .1 * x[0] * x[2] - .2 * x[1],
            .4 * x[2] * x[2] + .15 * x[0] * x[1] + .1 * x[2]};
}
std::array<Vec3, 3> patch_gradient(const Vec3& x) {
    return {{{2 * x[0] + .3, .2 * x[2], .2 * x[1]},
             {.1 * x[2], 1.4 * x[1] - .2, .1 * x[0]},
             {.15 * x[1], .15 * x[0], .8 * x[2] + .1}}};
}
Vec3 analytic_traction(const Material& m, const std::array<Vec3, 3>& g, const Vec3& n, double dt) {
    const double mu = m.young / (2 * (1 + m.poisson)),
                 lambda = m.young * m.poisson / ((1 + m.poisson) * (1 - 2 * m.poisson));
    const double trace = g[0][0] + g[1][1] + g[2][2] - 3 * m.expansion * dt;
    Vec3 t{};
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            t[i] += (mu * (g[i][j] + g[j][i]) +
                     (i == j ? lambda * trace - 2 * mu * m.expansion * dt : 0)) *
                    n[j];
    return t;
}
Mesh mesh(unsigned n, bool hanging) {
    Geometry g;
    g.regions = {{1, {{{1, .2, .1}, .73}}}};
    std::array<std::vector<double>, 3> seed;
    for (auto& axis : seed)
        for (unsigned i = 0; i <= n; ++i)
            axis.push_back(double(i) / n);
    auto bg = Background::create({}, seed, 10000);
    test::require(bool(bg), bg.error.c_str());
    if (hanging) {
        const Request split{bg.value->leaves().front().id, Split::Octree};
        test::require(bool(bg.value->refine({&split, 1})), "elastic quadratic hanging fixture");
    }
    auto built = build_mesh(*bg.value, g);
    test::require(bool(built), built.error.c_str());
    return *built.value;
}
void quadratic_patch() {
    const auto m = mesh(2, true);
    test::require(m.merged_count > 0, "elastic quadratic fixture must merge");
    const Material material{1, 5, .23, .002};
    k2::Problem p;
    p.materials = {{1, material}};
    p.dirichlet = [](const Vec3& x, std::size_t d) -> std::optional<double> {
        for (double a : x)
            if (std::abs(a) < 1e-12 || std::abs(a - 1) < 1e-12)
                return patch(x)[d];
        return std::nullopt;
    };
    const double mu = material.young / (2 * (1 + material.poisson)),
                 lambda = material.young * material.poisson /
                          ((1 + material.poisson) * (1 - 2 * material.poisson));
    p.source = [=](const Vec3&, int) { return Vec3{2, 1.4, .8} * (-lambda - 2 * mu); };
    p.neumann = [=](const Vec3& x, const Vec3& n, int) {
        return analytic_traction(material, patch_gradient(x), n, 1);
    };
    p.delta_temperature.assign(m.cells.size(), 1);
    const auto s = k2::solve_mechanics(m, p);
    test::require(bool(s), s.error.c_str());
    double error = 0, gradient_error = 0;
    for (std::size_t i = 0; i < s.value->dofs.size(); ++i) {
        const auto& dof = s.value->dofs[i];
        for (std::size_t d = 0; d < 3; ++d) {
            double expected = patch(dof.point)[d];
            if (dof.kind == k2::DofKind::FaceMean) {
                const auto& f = m.faces[dof.entity];
                expected =
                    integrate_face(m, f, [=](const Vec3& x) { return patch(x)[d]; }) / f.area;
            } else if (dof.kind == k2::DofKind::CellMean) {
                expected =
                    integrate_cell(m, dof.entity, [=](const Vec3& x) { return patch(x)[d]; }) /
                    m.cells[dof.entity].volume;
            }
            error = std::max(error, std::abs(s.value->values[3 * i + d] - expected));
        }
    }
    for (std::size_t e = 0; e < m.cells.size(); ++e)
        for (auto v : m.cells[e].vertices) {
            const auto& x = m.vertices[v];
            for (std::size_t d = 0; d < 3; ++d) {
                error = std::max(error, std::abs(s.value->cells[e].value(x, d) - patch(x)[d]));
                gradient_error = std::max(
                    gradient_error, norm(s.value->cells[e].gradient(x, d) - patch_gradient(x)[d]));
            }
        }
    std::cout << "k2 elastic patch cells=" << m.cells.size() << " merged=" << m.merged_count
              << " free=" << s.value->free_dofs << " error=" << error
              << " gradient_error=" << gradient_error << " residual=" << s.value->relative_residual
              << std::endl;
    test::require(error < 1e-9 && gradient_error < 1e-9,
                  "quadratic elastic patch must reproduce P2 and thermal traction");
}
} // namespace
int main() {
    try {
        std::cout << std::setprecision(12);
        quadratic_patch();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
