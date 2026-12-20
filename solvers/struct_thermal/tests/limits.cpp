#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <iostream>
#include <numeric>

using namespace chipcae::solvers::struct_thermal;
int main() {
    Kokkos::ScopeGuard guard;
    Problem p;
    p.x = p.y = p.z = {0, 1};
    p.materials = {{Tensor::scalar, {1}}};
    p.material = {0};
    Options o;
    o.max_iterations = 2147483647;
    if (solve(p, o)) {
        std::cerr << "unbounded iteration budget accepted\n";
        return 1;
    }
    o.max_iterations = 120;
    p.x.resize(2001);
    std::iota(p.x.begin(), p.x.end(), 0.);
    p.y = p.x;
    // Even without a material field, dimensions must be rejected first.
    auto r = solve(p, o);
    if (r || r.error().path != "grid")
        return 2;
    o.max_cells = 10000000;
    auto larger = solve(p, o);
    if (larger || larger.error().path != "material")
        return 7;
    o.max_cells = Options{}.max_cells;
    p.x = p.y = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    p.z.resize(30001);
    std::iota(p.z.begin(), p.z.end(), 0.);
    p.material.resize(8 * 8 * 30000);
    o.blocks = {8, 8, 1};
    auto b = solve(p, o);
    if (b || b.error().path != "grid")
        return 3;
    // Fine grid fits (96*96*434), but empty blocks on successive
    // coarse grids lift the aggregate above nine million slots.
    p.x.resize(65);
    std::iota(p.x.begin(), p.x.end(), 0.);
    p.y = p.x;
    p.z.resize(433);
    p.material.resize(64 * 64 * 432);
    o.blocks = {16, 16, 1};
    auto levels = solve(p, o);
    if (levels || levels.error().path != "grid")
        return 5;
    p.sources.resize(15, {{0, 0, 0}, {64, 64, 432}, 1});
    auto work = solve(p);
    if (work || work.error().path != "sources")
        return 6;
    p.x.resize(9);
    p.y.resize(9);
    p.z = {0, 1};
    p.material.resize(64);
    p.sources.assign(100001, {{0, 0, 0}, {1, 1, 1}, 1});
    if (solve(p))
        return 4;
}
