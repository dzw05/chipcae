#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
using namespace chipcae::solvers::struct_thermal;
int main() {
    Kokkos::ScopeGuard guard;
    Problem p;
    p.x = {0, .2, .5, .9, 1};
    p.y = {0, .3, .4, 1};
    p.z = {0, .1, .4, 1};
    p.ambient_K = 301;
    p.materials = {{Tensor::diag3, {3, 2, 5}}, {Tensor::scalar, {.7}}};
    for (int i = 0; i < 18; ++i)
        p.material.insert(p.material.end(), {0, 1});
    p.sources = {{{0, .1, 0}, {.7, .6, .4}, 1}};
    auto ref = solve(p);
    if (!ref)
        return 1;
    for (auto mode : {Operator::sparse, Operator::matrix_free}) {
        Options o;
        o.blocks = {3, 2, 1};
        o.op = mode;
        auto r = solve(p, o);
        if (!r || !(r.value().true_relative_residual <= 3e-10))
            return 2;
        for (std::size_t c = 0; c < p.material.size(); ++c)
            if (!(std::abs(r.value().rise[c] - ref.value().rise[c]) < 1e-10))
                return 3;
    }
}
