#include "chipcae/adapt/cutcell/quadrature.hpp"
#include "chipcae/adapt/cutcell/vem2.hpp"
#include "common.hpp"

#include <algorithm>
#include <iomanip>

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
namespace {
double exact(const Vec3& x) {
    return 2 + x[0] - .2 * x[1] + .4 * x[2] + x[0] * x[0] + .3 * x[1] * x[1] + .7 * x[2] * x[2] +
           .2 * x[0] * x[1] - .1 * x[1] * x[2] + .5 * x[0] * x[2];
}
Vec3 gradient(const Vec3& x) {
    return {1 + 2 * x[0] + .2 * x[1] + .5 * x[2],
            -.2 + .6 * x[1] + .2 * x[0] - .1 * x[2],
            .4 + 1.4 * x[2] - .1 * x[1] + .5 * x[0]};
}
} // namespace
int main() {
    try {
        Geometry g;
        g.regions = {{1, {{{1, .2, .1}, .73}}}};
        const std::array<std::vector<double>, 3> seed{{{0, .5, 1}, {0, .5, 1}, {0, .5, 1}}};
        auto bg = Background::create({}, seed, 1000);
        test::require(bool(bg), bg.error.c_str());
        const Request split{bg.value->leaves().front().id, Split::Octree};
        test::require(bool(bg.value->refine({&split, 1})), "quadratic hanging fixture");
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        test::require(mesh.value->merged_count > 0, "quadratic fixture must merge cut cells");
        double sixth_moment = 0;
        for (std::size_t e = 0; e < mesh.value->cells.size(); ++e)
            sixth_moment +=
                k2::integrate_cell(*mesh.value, e, [](const Vec3& x) { return std::pow(x[0], 6); });
        // Integrate x^6 over 0<=x<=.73-.2*y-.1*z, 0<=y,z<=1 by hand.
        const double analytic_moment =
            (std::pow(.73, 9) - std::pow(.53, 9) - std::pow(.63, 9) + std::pow(.43, 9)) /
            (7 * 8 * 9 * .2 * .1);
        test::require(std::abs(sixth_moment - analytic_moment) < 1e-13,
                      "degree-six quadrature on retained merged and hanging pieces");
        k2::Problem p;
        p.materials = {{1, {2, 1, .3, 0}}};
        p.dirichlet = [](const Vec3& x, std::size_t) -> std::optional<double> {
            for (double d : x)
                if (std::abs(d) < 1e-12 || std::abs(d - 1) < 1e-12)
                    return exact(x);
            return std::nullopt;
        };
        // -k*Delta(exact)=-2*(2+.6+1.4)=-8; cut face has analytic flux.
        p.source = [](const Vec3&, int) { return Vec3{-8, 0, 0}; };
        p.neumann = [](const Vec3& x, const Vec3& n, int) {
            return Vec3{2 * dot(gradient(x), n), 0, 0};
        };
        const auto s = k2::solve_heat(*mesh.value, p);
        test::require(bool(s), s.error.c_str());
        double error = 0, projected_error = 0, gradient_error = 0;
        for (std::size_t i = 0; i < s.value->dofs.size(); ++i) {
            const auto& dof = s.value->dofs[i];
            double expected = exact(dof.point);
            if (dof.kind == k2::DofKind::FaceMean) {
                const auto& f = mesh.value->faces[dof.entity];
                expected = integrate_face(*mesh.value, f, exact) / f.area;
            } else if (dof.kind == k2::DofKind::CellMean) {
                expected = integrate_cell(*mesh.value, dof.entity, exact) /
                           mesh.value->cells[dof.entity].volume;
            }
            error = std::max(error, std::abs(s.value->values[i] - expected));
        }
        for (std::size_t e = 0; e < mesh.value->cells.size(); ++e) {
            const auto& c = mesh.value->cells[e];
            for (auto v : c.vertices) {
                const auto& x = mesh.value->vertices[v];
                projected_error =
                    std::max(projected_error, std::abs(s.value->cells[e].value(x) - exact(x)));
                gradient_error =
                    std::max(gradient_error, norm(s.value->cells[e].gradient(x) - gradient(x)));
            }
        }
        std::cout << std::setprecision(12) << "k2 heat patch cells=" << mesh.value->cells.size()
                  << " merged=" << mesh.value->merged_count << " dofs=" << s.value->dofs.size()
                  << " free=" << s.value->free_dofs << " dof_error=" << error
                  << " polynomial_error=" << projected_error << " gradient_error=" << gradient_error
                  << " residual=" << s.value->relative_residual << '\n';
        test::require(error < 1e-9 && projected_error < 1e-9 && gradient_error < 1e-9,
                      "quadratic heat patch must reproduce all P2 coefficients and moments");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
