#include "chipcae/adapt/cutcell/indicators.hpp"
#include "common.hpp"

#include <numeric>

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        Geometry g;
        g.regions = {{1, {{{1, 1, 0}, .73}}}, {2, {}}};
        const std::array<std::vector<double>, 3> seed{{{0, .5, 1}, {0, .5, 1}, {0, .5, 1}}};
        auto bg = Background::create({}, seed, 1000);
        test::require(bool(bg), bg.error.c_str());
        const std::array<Request, 1> split{{{bg.value->leaves().front().id, Split::Octree}}};
        test::require(bool(bg.value->refine(split)), "hanging-node fixture refinement");
        const auto m = build_mesh(*bg.value, g);
        test::require(bool(m), m.error.c_str());
        const auto& mesh = *m.value;
        auto projection = projections(mesh);
        test::require(bool(projection), projection.error.c_str());
        HeatProblem heat;
        heat.materials = {{1, {}}, {2, {}}};
        MechanicsProblem mechanics;
        mechanics.materials = heat.materials;
        mechanics.delta_temperature.resize(mesh.cells.size());
        Solution t, u;
        t.projection = u.projection = *projection.value;
        t.field =
            project_field(mesh, t.projection, std::vector<double>(mesh.vertices.size(), 1), 1);
        std::vector<double> nodal(3 * mesh.vertices.size()), direction(nodal.size());
        for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
            const auto& x = mesh.vertices[v];
            nodal[3 * v + 2] = std::sin(1.1 * x[0] + .4) * std::cos(.9 * x[1] + .17) +
                               .13 * x[0] * x[1] + .05 * x[2];
            direction[3 * v + 2] = .1 * std::sin(1.4 * x[0] + .7 * x[1] + .9 * x[2]);
        }
        u.field = project_field(mesh, u.projection, nodal, 3);
        const auto q = quantities(mesh, heat, mechanics, t, u, 0);
        test::require(bool(q), q.error.c_str());
        // PV is positively homogeneous. Any actual nodal PV subgradient must
        // satisfy J'(u)u=J(u), including at tied extrema. A smoothed load fails.
        const double euler = std::inner_product(
            q.value->derivative[1].begin(), q.value->derivative[1].end(), nodal.begin(), 0.);
        test::require(std::abs(euler - q.value->value[1]) < 1e-10,
                      "warp adjoint must differentiate the reported nodal PV");
        auto plus = u, minus = u;
        constexpr double step = 1e-6;
        for (std::size_t i = 0; i < nodal.size(); ++i) {
            plus.field.nodal[i] += step * direction[i];
            minus.field.nodal[i] -= step * direction[i];
        }
        const auto qp = quantities(mesh, heat, mechanics, t, plus, 0);
        const auto qm = quantities(mesh, heat, mechanics, t, minus, 0);
        test::require(bool(qp) && bool(qm), "perturbed warp outputs");
        const double fd = (qp.value->value[1] - qm.value->value[1]) / (2 * step);
        const double dual = std::inner_product(
            q.value->derivative[1].begin(), q.value->derivative[1].end(), direction.begin(), 0.);
        test::require(std::abs(fd - dual) < 2e-8, "nodal PV adjoint finite difference");
        std::cout << "warp PV=" << q.value->value[1] << " derivative=" << dual << " FD=" << fd
                  << " Euler_defect=" << std::abs(euler - q.value->value[1]) << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
