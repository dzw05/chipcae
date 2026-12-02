#include "chipcae/adapt/cutcell/indicators.hpp"
#include "common.hpp"

#include <numbers>
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        Mesh m;
        m.cells.resize(2);
        m.cells[0].material = 2;
        m.cells[1].material = 3;
        TractionRestriction r{{}, {1, 0, 0}, {0, 1, 0}, 2, 2, 0, 1, 2};
        Face f;
        f.owners = {0, 1};
        f.vertices = {0, 1, 2, 3};
        f.area = 16;
        f.normal = {0, 0, 1};
        m.vertices = {{-2, -2, 1}, {2, -2, 1}, {2, 2, 1}, {-2, 2, 1}};
        auto area = restricted_interface_area(m, f, r);
        test::require(bool(area), area.error.c_str());
        test::close(*area.value, 12.25, "die top excludes physical edge strips");
        m.vertices = {{2, -2, 0}, {2, 2, 0}, {2, 2, 1}, {2, -2, 1}};
        f.normal = {1, 0, 0};
        f.area = 4;
        area = restricted_interface_area(m, f, r);
        test::require(bool(area), area.error.c_str());
        test::close(*area.value, 1.75, "vertical edges and outline edges excluded");
        // One outside layer interface containing a quarter circle around a die corner.
        m.cells[0].material = 1;
        m.vertices = {{2, 2, 0}, {3, 2, 0}, {3, 3, 0}, {2, 3, 0}};
        f.normal = {0, 0, 1};
        f.area = 1;
        area = restricted_interface_area(m, f, r);
        test::require(bool(area), area.error.c_str());
        test::close(*area.value, 1 - std::numbers::pi / 64, "exact circular corner exclusion");
        // Split the same face: the integral must be additive across mesh faces.
        double sum = 0;
        for (int i = 0; i < 4; ++i) {
            const double x = 2 + .25 * i;
            m.vertices = {{x, 2, 0}, {x + .25, 2, 0}, {x + .25, 3, 0}, {x, 3, 0}};
            f.area = .25;
            const auto part = restricted_interface_area(m, f, r);
            test::require(bool(part), part.error.c_str());
            sum += *part.value;
        }
        test::close(sum, *area.value, "restriction independent of face subdivision");
        Geometry g;
        g.domain = {{-3, -3, 0}, {3, 3, 2}};
        g.regions = {{2,
                      {{{1, 0, 0}, 2},
                       {{-1, 0, 0}, 2},
                       {{0, 1, 0}, 2},
                       {{0, -1, 0}, 2},
                       {{0, 0, -1}, -.5},
                       {{0, 0, 1}, 1.5}}},
                     {1, {{{0, 0, 1}, .5}}},
                     {3, {}}};
        const std::array<std::vector<double>, 3> seed{{{-3, 0, 3}, {-3, 0, 3}, {0, .5, 2}}};
        const auto bg = Background::create(g.domain, seed, 100);
        test::require(bool(bg), bg.error.c_str());
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        const auto projection = projections(*mesh.value);
        test::require(bool(projection), projection.error.c_str());
        Solution heat, mech;
        heat.projection = mech.projection = *projection.value;
        std::vector<double> t(mesh.value->vertices.size(), 2), u(3 * t.size()), direction(u.size());
        for (std::size_t i = 0; i < t.size(); ++i)
            for (std::size_t d = 0; d < 3; ++d) {
                u[3 * i + d] = .013 * mesh.value->vertices[i][d];
                direction[3 * i + d] = .01 * std::sin(double(3 * i + d));
            }
        heat.field = project_field(*mesh.value, heat.projection, t, 1);
        mech.field = project_field(*mesh.value, mech.projection, u, 3);
        HeatProblem hp;
        MechanicsProblem mp;
        mp.materials = {{1, {1, 2, .3, .01}}, {2, {1, 3, .2, .02}}, {3, {1, 4, .3, .01}}};
        mp.delta_temperature.resize(mesh.value->cells.size(), 1);
        const TractionRestriction restriction{{}, {1, 0, 0}, {0, 1, 0}, 2, 2, .5, 1.5, 2};
        const auto q = quantities(*mesh.value, hp, mp, heat, mech, 0, &restriction);
        test::require(bool(q), q.error.c_str());
        double derivative = 0;
        for (std::size_t i = 0; i < u.size(); ++i)
            derivative += q.value->derivative[2][i] * direction[i];
        std::array<double, 2> value{};
        for (std::size_t side = 0; side < 2; ++side) {
            auto perturbed = u;
            for (std::size_t i = 0; i < u.size(); ++i)
                perturbed[i] += (side == 0 ? 1e-5 : -1e-5) * direction[i];
            mech.field = project_field(*mesh.value, mech.projection, perturbed, 3);
            const auto vq = quantities(*mesh.value, hp, mp, heat, mech, 0, &restriction);
            test::require(bool(vq), vq.error.c_str());
            value[side] = vq.value->value[2];
        }
        test::require(std::abs((value[0] - value[1]) / 2e-5 - derivative) < 1e-8,
                      "restricted traction adjoint is derivative of the restricted functional");
        // Reversing an interior face representation cannot change a physical resultant.
        mech.field = project_field(*mesh.value, mech.projection, u, 3);
        auto reversed = *mesh.value;
        for (auto& face : reversed.faces)
            if (face.owners.size() == 2) {
                std::swap(face.owners[0], face.owners[1]);
                face.normal = -face.normal;
            }
        const auto reversed_q = quantities(reversed, hp, mp, heat, mech, 0, &restriction);
        test::require(bool(reversed_q), reversed_q.error.c_str());
        test::require(norm(q.value->interface_force - reversed_q.value->interface_force) < 1e-12,
                      "interface force uses a physical material orientation");
        test::require(norm(q.value->interface_moment - reversed_q.value->interface_moment) < 1e-12,
                      "interface moment uses a physical material orientation");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
