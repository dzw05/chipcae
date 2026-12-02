#include "chipcae/adapt/cutcell/indicators.hpp"
#include "common.hpp"

#include <algorithm>
#include <iostream>
#include <numbers>
#include <set>

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        const Vec3 n = Vec3{1, .3, .2} / norm(Vec3{1, .3, .2});
        Geometry g;
        g.domain = {{-1, -1, 0}, {1, 1, 1}};
        const double angle = 17 * std::numbers::pi / 180;
        const Vec3 axis_u{std::cos(angle), std::sin(angle), 0},
            axis_v{-std::sin(angle), std::cos(angle), 0};
        const std::vector<HalfSpace> prism{{axis_u, .3},
                                           {-axis_u, .3},
                                           {axis_v, .3},
                                           {-axis_v, .3},
                                           {{0, 0, 1}, .7},
                                           {{0, 0, -1}, -.2}};
        auto prism_left = prism, prism_right = prism;
        prism_left.push_back({n, .1});
        prism_right.push_back({-n, -.1});
        // Retain the rotated-prism cuts from T1 while assigning materials by the
        // tilted interface, for which a nonconstant two-material patch is analytic.
        g.regions = {{1, prism_left}, {2, prism_right}, {1, {{n, .1}}}, {2, {{{1, 0, .2}, .8}}}};
        const std::array<std::vector<double>, 3> seed{
            {{-1, -.5, 0, .5, 1}, {-1, -.5, 0, .5, 1}, {0, .5, 1}}};
        auto bg = Background::create(g.domain, seed, 4096, {.5});
        test::require(bool(bg), bg.error.c_str());
        const Request r{bg.value->leaves()[5].id, Split::Octree};
        test::require(bool(bg.value->refine({&r, 1})), "patch refinement");
        auto built = build_mesh(*bg.value, g);
        test::require(bool(built), built.error.c_str());
        const auto& mesh = *built.value;
        test::require(mesh.merged_count > 0, "patch must exercise merged elements");
        const auto boundary = boundary_vertices(mesh);
        const Materials materials{{1, {2, 3, .27, .0002}}, {2, {7, 8, .31, .0007}}};
        const auto exact_t = [&](const Vec3& x) {
            const double s = dot(n, x) - .1;
            return 2 + dot(cross(n, {0, 0, 1}) * .2, x) + .7 * (s <= 0 ? s : s * 2 / 7);
        };
        HeatProblem heat;
        heat.materials = materials;
        heat.dirichlet = [&](std::size_t v, const Vec3& x, std::size_t) -> std::optional<double> {
            return boundary[v] ? std::optional<double>(exact_t(x)) : std::nullopt;
        };
        auto th = solve_heat(mesh, heat);
        test::require(bool(th), th.error.c_str());
        double t_error = 0;
        std::set<std::size_t> active;
        for (const auto& c : mesh.cells)
            active.insert(c.vertices.begin(), c.vertices.end());
        for (auto v : active)
            t_error =
                std::max(t_error, std::abs(th.value->field.nodal[v] - exact_t(mesh.vertices[v])));
        test::require(t_error / 3 < 1e-9, "two-material heat patch error");
        const std::array<Vec3, 3> a0{{{.01, .003, -.002}, {.001, -.004, .002}, {.002, .001, .007}}};
        const auto analytic_traction = [&](const Material& mat) {
            const double mu0 = mat.young / (2 * (1 + mat.poisson));
            const double lambda0 =
                mat.young * mat.poisson / ((1 + mat.poisson) * (1 - 2 * mat.poisson));
            const double tr = a0[0][0] + a0[1][1] + a0[2][2] - 3 * mat.expansion;
            Vec3 t = n * (lambda0 * tr - 2 * mu0 * mat.expansion);
            for (std::size_t i = 0; i < 3; ++i)
                for (std::size_t j = 0; j < 3; ++j)
                    t[i] += mu0 * (a0[i][j] + a0[j][i]) * n[j];
            return t;
        };
        const auto rhs = analytic_traction(materials.at(1)) - analytic_traction(materials.at(2));
        const auto m = materials.at(2);
        const double mu = m.young / (2 * (1 + m.poisson));
        const double lambda = m.young * m.poisson / ((1 + m.poisson) * (1 - 2 * m.poisson));
        const Vec3 a = (rhs - n * dot(rhs, n)) / mu + n * (dot(rhs, n) / (lambda + 2 * mu));
        const auto exact_u = [&](const Vec3& x, std::size_t d) {
            return dot(a0[d], x) + a[d] * std::max(0., dot(n, x) - .1);
        };
        MechanicsProblem mechanics;
        mechanics.materials = materials;
        mechanics.delta_temperature.assign(mesh.cells.size(), 1);
        mechanics.dirichlet =
            [&](std::size_t v, const Vec3& x, std::size_t d) -> std::optional<double> {
            return boundary[v] ? std::optional<double>(exact_u(x, d)) : std::nullopt;
        };
        auto elastic = solve_mechanics(mesh, mechanics);
        test::require(bool(elastic), elastic.error.c_str());
        double u_error = 0;
        for (auto v : active)
            for (std::size_t d = 0; d < 3; ++d)
                u_error = std::max(
                    u_error,
                    std::abs(elastic.value->field.nodal[3 * v + d] - exact_u(mesh.vertices[v], d)));
        test::require(u_error / .02 < 1e-9, "two-material elasticity patch error");
        const auto heat_eq = heat_balance(mesh, heat, *th.value);
        test::require(bool(heat_eq), heat_eq.error.c_str());
        const auto mech_eq = mechanics_balance(mesh, mechanics, *elastic.value);
        test::require(bool(mech_eq), mech_eq.error.c_str());
        test::require(heat_eq.value->maximum_relative_residual <= 1e-10, "heat power balance");
        test::require(mech_eq.value->maximum_relative_residual <= 1e-10, "mechanics force balance");
        test::require(mech_eq.value->maximum_moment_defect <= 1e-10, "patch moment balance");
        HeatProblem nonpatch = heat;
        nonpatch.source = [](const Vec3&, int) { return 1.; };
        const auto nonpatch_t = solve_heat(mesh, nonpatch);
        test::require(bool(nonpatch_t), nonpatch_t.error.c_str());
        const auto nonpatch_eq = heat_balance(mesh, nonpatch, *nonpatch_t.value);
        test::require(bool(nonpatch_eq), nonpatch_eq.error.c_str());
        test::require(heat_eq.value->energy_estimate < 1e-8 * nonpatch_eq.value->energy_estimate,
                      "patch heat indicator relative to nonpatch");
        MechanicsProblem nonpatch_m = mechanics;
        nonpatch_m.body_force = [](const Vec3&, int) { return Vec3{1, .5, -.2}; };
        const auto nonpatch_u = solve_mechanics(mesh, nonpatch_m);
        test::require(bool(nonpatch_u), nonpatch_u.error.c_str());
        const auto nonpatch_meq = mechanics_balance(mesh, nonpatch_m, *nonpatch_u.value);
        test::require(bool(nonpatch_meq), nonpatch_meq.error.c_str());
        test::require(mech_eq.value->energy_estimate < 1e-8 * nonpatch_meq.value->energy_estimate,
                      "patch mechanics indicator relative to nonpatch");
        const auto qoi = quantities(mesh, heat, mechanics, *th.value, *elastic.value, 2);
        test::require(bool(qoi), qoi.error.c_str());
        double load_sum = 0;
        for (double load : qoi.value->derivative[0])
            load_sum += load;
        test::require(std::abs(load_sum - 1) < 1e-12,
                      "regularised temperature functional normalisation");
        std::array<double, 3> plane_derivative{};
        auto tilted = *elastic.value;
        std::vector<double> direction(tilted.field.nodal.size());
        for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
            const auto& x = mesh.vertices[v];
            const double load = qoi.value->derivative[1][3 * v + 2];
            plane_derivative[0] += load;
            plane_derivative[1] += load * x[0];
            plane_derivative[2] += load * x[1];
            tilted.field.nodal[3 * v + 2] += .11 + .2 * x[0] - .3 * x[1];
            for (std::size_t d = 0; d < 3; ++d)
                direction[3 * v + d] =
                    .01 * static_cast<double>(d + 1) * std::sin(1.2 * x[0] + .4 * x[1] + .8 * x[2]);
        }
        test::require(norm(plane_derivative) < 1e-12, "warpage adjoint must annihilate planes");
        tilted.field = project_field(mesh, tilted.projection, tilted.field.nodal, 3);
        const auto tilted_q = quantities(mesh, heat, mechanics, *th.value, tilted, 2);
        test::require(bool(tilted_q), tilted_q.error.c_str());
        test::require(std::abs(tilted_q.value->value[1] - qoi.value->value[1]) < 1e-12,
                      "area weighted plane removal invariance");
        auto plus = *elastic.value, minus = *elastic.value;
        constexpr double step = 1e-5;
        double analytic_derivative = 0;
        for (std::size_t v = 0; v < direction.size(); ++v) {
            plus.field.nodal[v] += step * direction[v];
            minus.field.nodal[v] -= step * direction[v];
            analytic_derivative += qoi.value->derivative[2][v] * direction[v];
        }
        plus.field = project_field(mesh, plus.projection, plus.field.nodal, 3);
        minus.field = project_field(mesh, minus.projection, minus.field.nodal, 3);
        const auto qp = quantities(mesh, heat, mechanics, *th.value, plus, 2);
        const auto qn = quantities(mesh, heat, mechanics, *th.value, minus, 2);
        test::require(bool(qp) && bool(qn), "traction derivative evaluation");
        const double fd = (qp.value->value[2] - qn.value->value[2]) / (2 * step);
        test::require(std::abs(fd - analytic_derivative) < 1e-7 * (1 + std::abs(fd)),
                      "traction QoI derivative finite difference");
        const auto patch_goals =
            goal_estimates(mesh, heat, mechanics, *th.value, *elastic.value, *qoi.value);
        test::require(bool(patch_goals), patch_goals.error.c_str());
        for (const auto& goal : patch_goals.value->goal)
            test::require(goal.eta < 1e-8, "patch DWR should be roundoff");
        double stabilization = 0;
        for (double e : th.value->stabilization)
            stabilization += e;
        for (double e : elastic.value->stabilization)
            stabilization += e;
        test::require(stabilization < 1e-20, "affine patch stabilization is not roundoff");
        // A refined field is evaluated through the old cell's affine projection.
        std::vector<Request> all;
        for (const auto& leaf : bg.value->leaves())
            all.push_back({leaf.id, Split::Octree});
        test::require(bool(bg.value->refine(all)), "transfer refinement");
        auto fine = build_mesh(*bg.value, g);
        test::require(bool(fine), fine.error.c_str());
        const auto transferred = transfer(mesh, *th.value, *fine.value);
        test::require(bool(transferred), transferred.error.c_str());
        double transfer_error = 0;
        for (const auto& c : fine.value->cells)
            for (auto v : c.vertices)
                transfer_error =
                    std::max(transfer_error,
                             std::abs((*transferred.value)[v] - exact_t(fine.value->vertices[v])));
        test::require(transfer_error / 3 < 1e-9, "affine projection transfer");
        std::cout << "T2 cells=" << mesh.cells.size() << " merged=" << mesh.merged_count
                  << " heat_error=" << t_error << " mechanics_error=" << u_error
                  << " stabilization=" << stabilization
                  << " heat_balance=" << heat_eq.value->maximum_relative_residual
                  << " force_balance=" << mech_eq.value->maximum_relative_residual
                  << " heat_eta=" << heat_eq.value->energy_estimate
                  << " mech_eta=" << mech_eq.value->energy_estimate
                  << " moment=" << mech_eq.value->maximum_moment_defect
                  << " dwr_T=" << patch_goals.value->goal[0].eta
                  << " dwr_warp=" << patch_goals.value->goal[1].eta
                  << " dwr_traction=" << patch_goals.value->goal[2].eta
                  << " transfer_error=" << transfer_error << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
