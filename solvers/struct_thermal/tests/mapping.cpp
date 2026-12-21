#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
using namespace chipcae::solvers::struct_thermal;

int main() {
    Kokkos::ScopeGuard guard;
    Field xy{0, 1}, z{0, 1, 3};
    std::vector<Triple> table{{7, 8, 2}, {3, 4, 1}};
    std::vector<std::uint32_t> ids{1, 0};
    std::vector<std::uint8_t> flags{1, 0};
    auto mapped = [&](Tensor kind, std::size_t count) {
        return mapped_problem(kind, xy, xy, z, table, ids, flags, count);
    };
    auto p = mapped(Tensor::diag3, 1);
    if (!p)
        return 1;
    // Two equal layer resistances and unit convection resistance, heat flux 2.
    p.value().ambient_K = 306;
    p.value().h = 1;
    auto r = solve(p.value());
    if (!r || !(std::abs(r.value().rise[0] - 1) < 1e-10 && std::abs(r.value().rise[1] - 3) < 1e-10))
        return 2;
    if (mapped(Tensor::scalar, 1) || mapped(Tensor::diag3, 0) || mapped(Tensor::inplane2_kz, 1))
        return 3;
    ids[0] = 2;
    if (mapped(Tensor::diag3, 1))
        return 4;
    ids.pop_back();
    if (mapped(Tensor::diag3, 1))
        return 5;
}
