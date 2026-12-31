#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
#include <iostream>
#include <string>
using namespace chipcae::solvers::struct_thermal;
int main(int argc, char** argv) {
    const std::string mutation = argc > 1 ? argv[1] : "";
    Kokkos::ScopeGuard guard(argc, argv);
    for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free}) {
        Problem p;
        for (int i = 0; i <= 8; ++i)
            p.x.push_back(i * .001);
        p.y = {0, .01};
        p.z = p.x;
        p.materials = {{Tensor::scalar, {10, 10, 10}}};
        p.material.assign(64, 0);
        p.bottom_K = 300;
        p.boundaries.assign(6, {BoundaryKind::adiabatic, 0, 0});
        p.boundaries[5] = {BoundaryKind::convective, 310, 1000};
        p.surface_sources.push_back({{0, 0, 0}, {.008, .01, 0}, .001});
        // Test-only fault injection. Doubling G=A/(half+1/h) is represented
        // by a modified film resistance; the analytic receipt stays unchanged.
        if (mutation == "double_robin") {
            const double half = .0005 / 10;
            p.boundaries[5].h = 1 / ((half + 1 / 1000.) / 2 - half);
        }
        if (mutation == "double_surface")
            p.surface_sources[0].watts *= 2;
        Options o;
        o.op = op;
        auto result = solve(p, o);
        if (!result) {
            std::cerr << result.error().path << " " << result.error().reason << '\n';
            return 1;
        }
        const auto& r = result.value();
        bool ok = std::abs(r.balance.input_W - .001) < 1e-9 &&
                  std::abs(r.balance.injected_W - .001) < 1e-9 &&
                  std::abs(r.balance.side_W[5] - .001) < 1e-9;
        for (int i = 0; i < 64; ++i) {
            const double expected =
                10 + .001 / 8e-5 * (1. / 1000 + (.008 - (i % 8 + .5) * .001) / 10);
            ok = ok && std::abs(r.rise[i] - expected) < 1e-9;
        }
        std::cout << "op=" << int(op) << " input=" << r.balance.input_W
                  << " robin=" << r.balance.side_W[5] << " analytic=" << ok << '\n';
        if (!ok)
            return 1;
    }
}
