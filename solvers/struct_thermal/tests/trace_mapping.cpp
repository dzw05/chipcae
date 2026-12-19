#include "chipcae/solvers/struct_thermal/trace_adapter.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
#include <iostream>

namespace trace = chipcae::mesh::trace;
using namespace chipcae::solvers::struct_thermal;

int main() {
    Kokkos::ScopeGuard guard;
    trace::Mapping m{};
    m.kind = trace::Kind::diag3;
    auto& projection = m.projection;
    projection.grid = {{0, .0002, .0007}, {0, .0003, .0007, .0012}, {0, 2e-6, 5e-6, 9e-6, 14e-6}};
    // Distinct tensors, reverse table order. A transpose cannot preserve the IDs.
    for (int n = 23; n >= 0; --n)
        m.materials.push_back({10. + n, 100. + n, 1. + n});
    for (unsigned n = 0; n < 24; ++n) {
        projection.material.push_back(23 - n);
        projection.direction.push_back(n == 2 ? 1 : n == 17 ? 128 : 0);
    }
    m.direction_count = 2;
    auto mapped = mapped_problem(m);
    if (!mapped || m.direction_warning().empty())
        return 1;
    auto& p = mapped.value();
    auto near = [](double a, double b) { return std::abs(a - b) < 1e-16 + 1e-12 * std::abs(b); };
    if (p.x.size() != 3 || p.y.size() != 4 || p.z.size() != 5 || p.material.size() != 24 ||
        p.direction.size() != 24 || p.materials.size() != 24)
        return 2;
    auto result = solve(p);
    if (!result)
        return 3;
    const double dx[]{200e-6, 500e-6}, dy[]{300e-6, 400e-6, 500e-6}, dz[]{2e-6, 3e-6, 4e-6, 5e-6};
    const auto& g = result.value().op;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 4; ++k) {
                int c = (i * 3 + j) * 4 + k;
                if (p.material[c] != unsigned(23 - c) || p.direction[c] != (c == 2    ? 1
                                                                            : c == 17 ? 128
                                                                                      : 0))
                    return 4;
                auto mat = p.materials[p.material[c]];
                if (mat.tensor != Tensor::diag3 || !near(mat.k[0], 10 + c) ||
                    !near(mat.k[1], 100 + c) || !near(mat.k[2], 1 + c) ||
                    !near(p.x[i + 1] - p.x[i], dx[i]) || !near(p.y[j + 1] - p.y[j], dy[j]) ||
                    !near(p.z[k + 1] - p.z[k], dz[k]))
                    return 5;
                // Check positive-face conductances independently in W/K.
                double x =
                    i == 1 ? 0 : 2 * dy[j] * dz[k] / (dx[i] / (10 + c) + dx[i + 1] / (22 + c));
                double y =
                    j == 2 ? 0 : 2 * dx[i] * dz[k] / (dy[j] / (100 + c) + dy[j + 1] / (104 + c));
                double z = 2 * dx[i] * dy[j] /
                           (dz[k] / (1 + c) + (k == 3 ? 2. / p.h : dz[k + 1] / (2 + c)));
                if (!near(g.gx[c], x) || !near(g.gy[c], y) || !near(g.gz[c], z))
                    return 6;
            }
    m.direction_count = 1;
    if (mapped_problem(m))
        return 7;
    m.direction_count = 2;
    m.kind = trace::Kind::inplane2_kz;
    if (mapped_problem(m))
        return 8;
    std::cout << "trace::Mapping 2x3x4 cells=24 order=(i*ny+j)*nz+k lengths=m "
                 "diag3=kx,ky,kz faces=W/K direction_count=2 flags[2]=1 flags[17]=128 PASS\n";
}
