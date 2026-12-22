#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
#include <fstream>
#include <iostream>
#include <source_location>
#include <sstream>
#include <stdexcept>
using namespace chipcae::solvers::struct_thermal;
void check(bool ok, std::source_location loc = std::source_location::current()) {
    if (!ok)
        throw std::runtime_error("RB1 regression failed at " + std::to_string(loc.line()));
}
int main(int argc, char** argv) {
    Kokkos::ScopeGuard guard(argc, argv);
    Problem p;
    p.x = {0, .01};
    p.y = {0, .01};
    p.z = {0, .001, .002, .003};
    p.materials = {{Tensor::scalar, {10, 0, 0}}};
    p.material = {0, 0, 0};
    p.boundaries.resize(6, {BoundaryKind::adiabatic, 0, 0});
    check(!solve(p));
    p.surface_sources.push_back({{0, 0, 0}, {.01, .01, 0}, 30});
    check(!solve(p));
    p.boundaries[5] = {BoundaryKind::convective, 298.15, 1000};
    for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free}) {
        Options o;
        o.op = op;
        auto result = solve(p, o);
        if (!result)
            std::cerr << result.error().path << ": " << result.error().reason << "\n";
        check(bool(result));
        const auto& r = result.value();
        if (op == Operator::stencil && argc > 1) {
            std::ofstream out(argv[1]);
            write_audit_json(out, p, r);
        }
        check(std::abs(r.balance.injected_W - 30) < 3e-11);
        check(std::abs(r.balance.side_W[5] - 30) < 3e-11);
        for (int side = 0; side < 5; ++side)
            check(std::abs(r.balance.side_W[side]) < 3e-11);
        for (int k = 0; k < 3; ++k) {
            double expected = 298.15 + 30 / .0001 * (1. / 1000 + (.003 - (k + .5) * .001) / 10);
            check(std::abs(r.reference_K + r.rise[k] - expected) < 1e-9);
        }
        auto doubled = p;
        doubled.surface_sources[0].watts *= 2;
        auto wrong = solve(doubled, o);
        check(bool(wrong));
        // Independent receipt uses the original requested 30 W: a double RHS fails.
        check(std::abs(wrong.value().balance.side_W[5] - 30) / 30 > .99);
        std::ostringstream out;
        write_field(out, p, r);
        check(out.str().find("cv_id") != std::string::npos);
    }
    // Exercise every orientation through a coarsened, partitioned grid.
    Problem lateral;
    lateral.x = lateral.y = lateral.z = {0, .001, .002, .003, .004};
    lateral.materials = p.materials;
    lateral.material.resize(64, 0);
    for (int side = 0; side < 6; ++side) {
        lateral.boundaries.assign(6, {BoundaryKind::adiabatic, 0, 0});
        lateral.boundaries[side] = {BoundaryKind::fixed, 310, 0};
        for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free}) {
            Options o;
            o.op = op;
            o.blocks = {2, 2, 1};
            auto result = solve(lateral, o);
            check(bool(result));
            for (double rise : result.value().rise)
                check(std::abs(rise - 10) < 1e-7);
        }
    }
    auto twice = p;
    twice.surface_sources.push_back(p.surface_sources[0]);
    check(!solve(twice));
    p.boundaries[0] = {};
    check(!solve(p));
    p.boundaries.pop_back();
    check(!solve(p));
    p.materials.push_back({Tensor::scalar, {2, 0, 0}});
    auto a = assembly_problem(
        p, R"([{"name":"chip","lo":[0,0,0],"hi":[0.01,0.01,0.001],"material_id":1}])");
    check(bool(a));
    check(a.value().material[0] == 1 && a.value().material[1] == 0);
    check(!assembly_problem(p, R"([{"name":"bad","lo":[0,0,0],"hi":[1,1,1],"material_id":99}])"));
    std::cout << "RB1: analytic, 30W balance, singular, missing, duplicate and assembly passed\n";
}
