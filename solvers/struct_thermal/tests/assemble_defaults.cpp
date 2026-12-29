#include "../src/grid.hpp"

#include <cstring>
#include <iostream>
#include <stdexcept>
using namespace chipcae::solvers::struct_thermal;
namespace d = chipcae::solvers::struct_thermal::detail;
namespace chipcae::solvers::struct_thermal::detail {
void assemble(const Problem&, Level&, V, V, Operator);
}
int main() {
    Kokkos::ScopeGuard guard;
    Problem p;
    p.x = p.y = p.z = {0, 1};
    p.materials = {{Tensor::scalar, {10, 0, 0}}};
    p.material = {0};
    auto explicit_p = p;
    explicit_p.boundaries.assign(6, {BoundaryKind::adiabatic, 0, 0});
    explicit_p.boundaries[4] = {BoundaryKind::fixed, p.bottom_K, 0};
    explicit_p.boundaries[5] = {BoundaryKind::convective, p.ambient_K, p.h};
    for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free}) {
        d::LocalHalo halo(nullptr);
        d::Level a(d::Grid(1, 1, 1, 1, 1, halo, nullptr));
        d::Level b(d::Grid(1, 1, 1, 1, 1, halo, nullptr));
        d::V source("source", a.grid.size), r("rhs", a.grid.size), s("rhs", a.grid.size);
        d::assemble(p, a, source, r, op);
        d::assemble(explicit_p, b, source, s, op);
        auto equal = [](d::V x, d::V y) {
            auto hx = Kokkos::create_mirror_view_and_copy(Kokkos::HostSpace(), x);
            auto hy = Kokkos::create_mirror_view_and_copy(Kokkos::HostSpace(), y);
            return std::memcmp(hx.data(), hy.data(), hx.size() * sizeof(double)) == 0;
        };
        if (!equal(r, s) || !equal(a.gx, b.gx) || !equal(a.gy, b.gy) || !equal(a.gz, b.gz))
            return 1;
        for (int n : {0, 1, 5, 7}) {
            auto bad = p;
            bad.boundaries.resize(n);
            if (n == 0)
                bad.surface_sources.push_back({{0, 0, 0}, {1, 1, 0}, 1});
            try {
                d::assemble(bad, a, source, r, op);
                return 2;
            } catch (const std::invalid_argument&) {
            }
        }
    }
    std::cout << "direct assembly defaults bitwise equal; invalid boundaries rejected\n";
}
