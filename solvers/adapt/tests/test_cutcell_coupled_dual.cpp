#include "cutcell_coupled_goal.hpp"
#include "common.hpp"

#include <algorithm>
#include <iomanip>
#include <numeric>
using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
namespace {
double inner(const std::vector<double>& a, const std::vector<double>& b) {
    return std::inner_product(a.begin(), a.end(), b.begin(), 0.);
}
void check(bool bimaterial) {
    Geometry g;
    if (bimaterial)
        g.regions = {{1, {{{0, 0, 1}, .5}}}, {2, {}}};
    else
        g.regions = {{1, {}}};
    const std::array<std::vector<double>, 3> seed{{{0, .25, .5, .75, 1}, {0, .5, 1}, {0, .5, 1}}};
    const auto bg = Background::create({}, seed, 10000);
    test::require(bool(bg), bg.error.c_str());
    auto mesh = build_mesh(*bg.value, g);
    test::require(bool(mesh), mesh.error.c_str());
    HeatProblem hp;
    hp.materials = {{1, {1, 2, .25, .1}}, {2, {3, 5, .25, .04}}};
    hp.dirichlet = [](std::size_t, const Vec3& x, std::size_t) -> std::optional<double> {
        return std::abs(x[2]) < 1e-12 ? std::optional<double>{0.} : std::nullopt;
    };
    hp.source = [](const Vec3& x, int) { return 1 + x[0]; };
    auto heat = solve_heat(*mesh.value, hp);
    test::require(bool(heat), heat.error.c_str());
    MechanicsProblem mp;
    mp.materials = hp.materials;
    mp.dirichlet = rigid_constraints(*mesh.value);
    test::require(bool(set_temperature(*mesh.value, *heat.value, 0, mp)), "set heat");
    auto state = k2::mechanics_state(*mesh.value, mp);
    test::require(bool(state), state.error.c_str());
    const auto& u = *state.value->field.quadratic;
    const auto qoi = quantities(*mesh.value, hp, mp, *heat.value, *state.value, 0);
    test::require(bool(qoi), qoi.error.c_str());
    k2::Problem p;
    p.verification_direct = true;
    p.materials = mp.materials;
    p.delta_temperature = mp.delta_temperature;
    p.temperature_gradient = mp.temperature_gradient;
    p.dirichlet = [&](const Vec3& x, std::size_t d) { return mp.dirichlet(0, x, d); };
    const auto dual = k2::solve_adjoint(u, qoi.value->derivative[1]);
    test::require(bool(dual), dual.error.c_str());
    const auto load = detail::thermal_goal_load(*mesh.value, p, *heat.value, *dual.value, *qoi.value, 1);
    test::require(bool(load), load.error.c_str());
    const auto zt = solve_adjoint(*mesh.value, *heat.value, *load.value);
    test::require(bool(zt), zt.error.c_str());
    std::vector<double> delta(heat.value->field.nodal.size()), reduced(heat.value->free_dofs.size());
    for (std::size_t i = 0; i < reduced.size(); ++i) {
        reduced[i] = std::sin(1.7 * static_cast<double>(i + 1));
        delta[heat.value->free_dofs[i]] = reduced[i];
    }
    const auto db = heat.value->matrix.multiply(reduced);
    double adjoint = 0;
    for (std::size_t i = 0; i < db.size(); ++i)
        adjoint += db[i] * zt.value->nodal[heat.value->free_dofs[i]];
    std::array<double, 2> value{};
    for (std::size_t side = 0; side < 2; ++side) {
        auto nodal = heat.value->field.nodal;
        for (std::size_t i = 0; i < nodal.size(); ++i)
            nodal[i] += (side == 0 ? 1 : -1) * delta[i];
        auto perturbed = *heat.value;
        perturbed.field = project_field(*mesh.value, heat.value->projection, nodal, 1);
        test::require(bool(set_temperature(*mesh.value, perturbed, 0, mp)), "perturbed heat");
        p.delta_temperature = mp.delta_temperature;
        p.temperature_gradient = mp.temperature_gradient;
        const auto solved = k2::solve_mechanics(*mesh.value, p);
        test::require(bool(solved), solved.error.c_str());
        // Freeze the entire current PV derivative, including plane-fit weights.
        value[side] = inner(qoi.value->derivative[1], solved.value->values);
    }
    const double direct = (value[0] - value[1]) / 2;
    const double relative = std::abs(adjoint - direct) / std::max(std::abs(adjoint), std::abs(direct));
    std::cout << "dual bimaterial=" << bimaterial << " adjoint=" << adjoint << " direct=" << direct
              << " relative=" << relative << '\n';
    test::require(relative <= 1e-9, "exact coupled adjoint identity");
    p.delta_temperature.assign(mesh.value->cells.size(), 1);
    p.temperature_gradient.assign(mesh.value->cells.size(), {});
    auto constant = *heat.value;
    constant.field = project_field(*mesh.value, constant.projection, std::vector<double>(delta.size(), 1), 1);
    HeatProblem uniform = hp;
    uniform.source = {};
    uniform.neumann = {};
    const auto split = detail::coupled_goal_split(*mesh.value, uniform, p, constant, u, *qoi.value);
    test::require(bool(split), split.error.c_str());
    for (std::size_t q = 1; q < kQoiCount; ++q) {
        std::cout << "uniform q=" << q << " etaT=" << (*split.value)[q].eta_thermal
                  << " etaM=" << (*split.value)[q].eta_mechanical << '\n';
        test::require((*split.value)[q].eta_thermal <= 1e-14 * (*split.value)[q].eta_mechanical,
                      "uniform heat residual must vanish");
    }
    const auto corrupt = mesh.value->cells.front().pieces.front();
    mesh.value->pieces[corrupt].material += 10;
    test::require(!detail::thermal_goal_load(*mesh.value, p, constant, *dual.value, *qoi.value, 1),
                  "mixed-material thermal transpose must fail closed");
}
}
int main() {
    try {
        std::cout << std::setprecision(17);
        check(false);
        check(true);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
