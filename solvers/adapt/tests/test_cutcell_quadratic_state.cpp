#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "common.hpp"

#include <numbers>
#include <numeric>
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        // Analytic quadratic moments outside a rounded rectangle, at two
        // rotations. The square's second moment is isotropic in the xy plane.
        for (double angle : {0., 17. * std::numbers::pi / 180}) {
            Mesh m;
            m.vertices = {{-1, -1, .4}, {1, -1, .4}, {1, 1, .4}, {-1, 1, .4}};
            m.cells.resize(2);
            m.cells[0].material = 1;
            m.cells[1].material = 3;
            Face f;
            f.vertices = {0, 1, 2, 3};
            f.owners = {0, 1};
            f.normal = {0, 0, 1};
            f.area = 4;
            f.centroid = {0, 0, .4};
            const double a = .2, b = .25, r = .05;
            TractionRestriction zone{{},
                                     {std::cos(angle), std::sin(angle), 0},
                                     {-std::sin(angle), std::cos(angle), 0},
                                     a,
                                     b,
                                     .4,
                                     .6,
                                     2};
            const auto measure =
                restricted_interface_integral(m, f, zone, [](const Vec3&) { return 1.; });
            const auto moment = restricted_interface_integral(m, f, zone, [&](const Vec3& x) {
                const double u = dot(x, zone.u);
                return u * u;
            });
            test::require(bool(measure) && bool(moment), "restricted quadratic integration");
            const double removed = 4 * a * a * a * (b + r) / 3 +
                                   4 * b * (std::pow(a + r, 3) - a * a * a) / 3 +
                                   a * a * std::numbers::pi * r * r + 8 * a * r * r * r / 3 +
                                   std::numbers::pi * std::pow(r, 4) / 4;
            test::require(std::abs(*measure.value - (4 - 4 * a * b - 4 * r * (a + b) -
                                                     std::numbers::pi * r * r)) < 1e-12,
                          "analytic rounded-rectangle area");
            test::require(std::abs(*moment.value - (4. / 3 - removed)) < 1e-12,
                          "analytic rotated circular second moment");
        }
        Geometry g;
        g.regions = {{1, {{{0, 0, 1}, .5}}}, {2, {}}};
        const std::array<std::vector<double>, 3> seed{{{0, .5, 1}, {0, .5, 1}, {0, .5, 1}}};
        auto bg = Background::create({}, seed, 10000);
        test::require(bool(bg), bg.error.c_str());
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        MechanicsProblem p;
        p.materials = {{1, {1, 2, 0, 0}}, {2, {1, 2, 0, 0}}};
        p.delta_temperature.resize(mesh.value->cells.size());
        p.dirichlet = [](std::size_t, const Vec3& x, std::size_t d) -> std::optional<double> {
            for (double a : x)
                if (std::abs(a) < 1e-12 || std::abs(a - 1) < 1e-12)
                    return d == 2 ? x[0] * x[0] : 0.;
            return std::nullopt;
        };
        p.body_force = [](const Vec3&, int) { return Vec3{0, 0, -2}; };
        const auto state = k2::mechanics_state(*mesh.value, p);
        test::require(bool(state), state.error.c_str());
        test::require(bool(state.value->field.quadratic), "retain quadratic state");
        std::vector<Request> requests;
        for (const auto& leaf : bg.value->leaves())
            requests.push_back({leaf.id, Split::Octree});
        test::require(bool(bg.value->refine(requests)), "refine transfer target");
        const auto next = build_mesh(*bg.value, g);
        test::require(bool(next), next.error.c_str());
        const auto transferred =
            k2::transfer_state(*mesh.value, *state.value->field.quadratic, *next.value);
        test::require(bool(transferred), transferred.error.c_str());
        p.delta_temperature.resize(next.value->cells.size());
        const auto refined = k2::mechanics_state(*next.value, p, *transferred.value);
        test::require(bool(refined), refined.error.c_str());
        const auto& u = *refined.value->field.quadratic;
        test::require(transferred.value->size() == u.values.size(), "all P2 DOFs transferred");
        double error = 0;
        for (std::size_t i = 0; i < u.values.size(); ++i)
            error = std::max(error, std::abs(u.values[i] - (*transferred.value)[i]));
        test::require(error < 1e-9, "P2 transfer preserves points and integrated moments");
        HeatProblem hp;
        hp.materials = p.materials;
        hp.dirichlet = [](std::size_t, const Vec3&, std::size_t) {
            return std::optional<double>{1};
        };
        const auto heat = solve_heat(*mesh.value, hp);
        test::require(bool(heat), heat.error.c_str());
        p.delta_temperature.resize(mesh.value->cells.size());
        const auto q = quantities(*mesh.value, hp, p, *heat.value, *state.value, 0);
        test::require(bool(q), q.error.c_str());
        test::require(std::abs(q.value->value[1] - .25) < 1e-9, "quadratic top-area plane and PV");
        test::require(std::abs(q.value->value[2] - 2 / std::sqrt(3.)) < 1e-9,
                      "integrate affine traction squared exactly");
        for (std::size_t goal = 1; goal < 3; ++goal) {
            const double derivative =
                std::inner_product(q.value->derivative[goal].begin(),
                                   q.value->derivative[goal].end(),
                                   state.value->field.quadratic->values.begin(),
                                   0.);
            test::require(std::abs(derivative - q.value->value[goal]) < 1e-9,
                          "P2 QoI homogeneous directional derivative");
        }
        const auto estimates =
            goal_estimates(*mesh.value, hp, p, *heat.value, *state.value, *q.value);
        test::require(bool(estimates), estimates.error.c_str());
        test::require(estimates.value->goal[1].eta < 1e-9 && estimates.value->goal[2].eta < 1e-9,
                      "P2 patch has zero cubic-recovery mechanical residual");
        Geometry cut_geometry;
        cut_geometry.regions = {{1, {{{1, .2, .1}, .73}}}, {2, {}}};
        auto cut_background = Background::create({}, seed, 10000);
        test::require(bool(cut_background), cut_background.error.c_str());
        const Request split{cut_background.value->leaves().front().id, Split::Octree};
        test::require(bool(cut_background.value->refine({&split, 1})), "hanging transfer fixture");
        const auto cut_mesh = build_mesh(*cut_background.value, cut_geometry);
        test::require(bool(cut_mesh) && cut_mesh.value->merged_count > 0,
                      "cut merged transfer fixture");
        p.delta_temperature.resize(cut_mesh.value->cells.size());
        const auto cut_state = k2::mechanics_state(*cut_mesh.value, p);
        test::require(bool(cut_state), cut_state.error.c_str());
        requests.clear();
        for (const auto& leaf : cut_background.value->leaves())
            requests.push_back({leaf.id, Split::Octree});
        test::require(bool(cut_background.value->refine(requests)), "refine cut transfer fixture");
        const auto cut_next = build_mesh(*cut_background.value, cut_geometry);
        test::require(bool(cut_next), cut_next.error.c_str());
        const auto cut_transfer =
            k2::transfer_state(*cut_mesh.value, *cut_state.value->field.quadratic, *cut_next.value);
        test::require(bool(cut_transfer), cut_transfer.error.c_str());
        const auto cut_dofs = k2::layout(*cut_next.value);
        double cut_error = 0;
        for (std::size_t i = 0; i < cut_dofs.size(); ++i) {
            const auto& dof = cut_dofs[i];
            const auto square = [](const Vec3& x) { return x[0] * x[0]; };
            double expected = square(dof.point);
            if (dof.kind == k2::DofKind::FaceMean)
                expected =
                    k2::integrate_face(*cut_next.value, cut_next.value->faces[dof.entity], square) /
                    cut_next.value->faces[dof.entity].area;
            if (dof.kind == k2::DofKind::CellMean)
                expected = k2::integrate_cell(*cut_next.value, dof.entity, square) /
                           cut_next.value->cells[dof.entity].volume;
            cut_error = std::max(cut_error, std::abs((*cut_transfer.value)[3 * i + 2] - expected));
        }
        test::require(cut_error < 1e-9, "P2 transfer on cut merged hanging mesh");
        std::cout << "cut quadratic transfer error=" << cut_error << '\n';
        std::cout << "quadratic transfer/QoI error=" << error << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
