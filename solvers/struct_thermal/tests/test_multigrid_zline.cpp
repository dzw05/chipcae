#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
#include <iostream>
#include <string_view>

using namespace chipcae::solvers::struct_thermal;

int main(int argc, char** argv) {
    Kokkos::ScopeGuard runtime(argc, argv);
    if (argc != 2)
        return 2;
    const bool segmented = std::string_view(argv[1]) == "segmented";
    if (!segmented && std::string_view(argv[1]) != "uniform")
        return 2;
    // Synthetic zline-scan/1 geometry; AAAaaaAAAaaa, x anisotropy, z jumps.
    Problem p;
    p.x = segmented ? Field{0, .5, 1, 2, 3, 4, 5, 6, 7.5, 9} : Field{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    p.y = segmented ? Field{0, 1.5, 3, 4, 5, 6, 6.5, 7} : Field{0, 1, 2, 3, 4, 5, 6, 7};
    p.z = {0, 1, 2, 3, 4, 4.8, 6, 7, 8, 9, 10, 11, 12};
    for (auto* axis : {&p.x, &p.y, &p.z})
        for (auto& v : *axis)
            v /= 1000;
    p.materials = {{Tensor::diag3, {1, 1, 1}}, {Tensor::diag3, {10000000, 10000, 10000}}};
    for (int i = 0; i < 9 * 7; ++i)
        for (int k = 0; k < 12; ++k)
            p.material.push_back(static_cast<std::uint32_t>((k / 3) % 2));
    p.bottom_K = p.ambient_K = 308.15;
    p.h = 5000;
    p.sources = {{{.21 * p.x.back(), .33 * p.y.back(), .52 * p.z.back()},
                  {.61 * p.x.back(), .73 * p.y.back(), .86 * p.z.back()},
                  .03}};
    Options options;
    options.blocks = {3, 2, 1};
    options.max_iterations = 120;
    auto result = solve(p, options);
    if (!result) {
        std::cerr << "FAIL: native success required within 120 iterations: " << result.error().path
                  << ' ' << result.error().reason << '\n';
        return 1;
    }
    const auto& r = result.value();
    const int budget = segmented ? 25 : 18; // Brief: floor(1.5 * 17), floor(1.5 * 12).
    std::cout << "iterations=" << r.iterations << " residual=" << r.true_relative_residual << '\n';
    if (r.iterations > budget || !std::isfinite(r.true_relative_residual) ||
        r.true_relative_residual > 3e-10) {
        std::cerr << "FAIL: brief iteration/residual gate\n";
        return 1;
    }
    return 0;
}
