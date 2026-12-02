#include "chipcae/adapt/cutcell/amg.hpp"
#include "common.hpp"

#include <algorithm>
#include <iomanip>
#include <numeric>
using namespace chipcae::adapt::cutcell;
namespace {
struct Elasticity {
    CsrMatrix floating, fixed;
    std::vector<Vec3> points;
    std::vector<std::size_t> free;
};
Elasticity elasticity(unsigned n) {
    Elasticity e;
    const auto id = [n](unsigned i, unsigned j, unsigned k) {
        return (static_cast<std::size_t>(k) * (n + 1) + j) * (n + 1) + i;
    };
    for (unsigned k = 0; k <= n; ++k)
        for (unsigned j = 0; j <= n; ++j)
            for (unsigned i = 0; i <= n; ++i) {
                e.points.push_back({double(i) / n, double(j) / n, double(k) / n});
                if (i && j && k && i < n && j < n && k < n)
                    for (std::size_t d = 0; d < 3; ++d)
                        e.free.push_back(3 * id(i, j, k) + d);
            }
    std::vector<Triplet> entries;
    for (unsigned k = 0; k < n; ++k)
        for (unsigned j = 0; j < n; ++j)
            for (unsigned i = 0; i < n; ++i) {
                std::array<unsigned, 3> order{0, 1, 2};
                do {
                    std::array<unsigned, 3> x{i, j, k};
                    std::array<std::size_t, 4> v{id(i, j, k)};
                    for (std::size_t a = 0; a < 3; ++a) {
                        ++x[order[a]];
                        v[a + 1] = id(x[0], x[1], x[2]);
                    }
                    const auto a = e.points[v[1]] - e.points[v[0]],
                               b = e.points[v[2]] - e.points[v[0]],
                               c = e.points[v[3]] - e.points[v[0]];
                    const double det = dot(a, cross(b, c)), volume = std::abs(det) / 6;
                    std::array<Vec3, 4> g{
                        {{}, cross(b, c) / det, cross(c, a) / det, cross(a, b) / det}};
                    g[0] = -(g[1] + g[2] + g[3]);
                    // Isotropic P1 tetrahedron, lambda=mu=1: exact rigid kernel.
                    for (std::size_t p = 0; p < 4; ++p)
                        for (std::size_t q = 0; q < 4; ++q)
                            for (std::size_t d = 0; d < 3; ++d)
                                for (std::size_t f = 0; f < 3; ++f)
                                    entries.push_back(
                                        {3 * v[p] + d,
                                         3 * v[q] + f,
                                         volume * (g[p][d] * g[q][f] + g[p][f] * g[q][d] +
                                                   (d == f ? dot(g[p], g[q]) : 0))});
                } while (std::next_permutation(order.begin(), order.end()));
            }
    e.floating = compress(3 * e.points.size(), std::move(entries));
    const auto absent = std::numeric_limits<std::size_t>::max();
    std::vector<std::size_t> map(e.floating.size(), absent);
    for (std::size_t i = 0; i < e.free.size(); ++i)
        map[e.free[i]] = i;
    entries.clear();
    for (std::size_t i = 0; i < e.free.size(); ++i) {
        const auto row = e.free[i];
        for (auto p = e.floating.offsets[row]; p < e.floating.offsets[row + 1]; ++p)
            if (map[e.floating.columns[p]] != absent)
                entries.push_back({i, map[e.floating.columns[p]], e.floating.values[p]});
    }
    e.fixed = compress(e.free.size(), std::move(entries));
    return e;
}
} // namespace
int main() {
    try {
        std::cout << std::setprecision(12);
        for (unsigned n : {6U, 8U, 10U}) {
            const auto e = elasticity(n);
            std::vector<std::size_t> all(e.floating.size());
            std::iota(all.begin(), all.end(), 0);
            const auto rigid = amg_space(e.points, all, 3);
            test::require(rigid.modes.size() == 6, "six rigid modes required");
            double defect = 0;
            for (const auto& b : rigid.modes)
                for (double v : e.floating.multiply(b))
                    defect = std::max(defect, std::abs(v));
            test::require(defect < 1e-12, "floating elasticity A*RBM=0 to assembly roundoff");
            std::vector<double> exact(e.free.size());
            for (std::size_t i = 0; i < exact.size(); ++i) {
                const auto x = e.points[e.free[i] / 3];
                exact[i] = std::sin(2 * x[0] + x[1]) * std::cos(x[2]) + .1 * double(i % 3);
            }
            const auto rhs = e.fixed.multiply(exact);
            const auto result = amg_cg(e.fixed, rhs, amg_space(e.points, e.free, 3));
            test::require(bool(result), result.error.c_str());
            test::require(result.value->solver == "amg-cg", "iterative solver identity");
            test::require(result.value->relative_residual <= 1.6e-12, "unchanged true residual");
            double error = 0;
            long double residual_squared = 0, rhs_squared = 0;
            for (std::size_t i = 0; i < exact.size(); ++i) {
                error = std::max(error, std::abs(double(result.value->x[i]) - exact[i]));
                long double residual = rhs[i];
                for (auto p = e.fixed.offsets[i]; p < e.fixed.offsets[i + 1]; ++p)
                    residual -= e.fixed.values[p] * result.value->x[e.fixed.columns[p]];
                residual_squared += residual * residual;
                rhs_squared += static_cast<long double>(rhs[i]) * rhs[i];
                test::require(std::abs(residual) < 2e-11, "independent original CSR residual");
            }
            test::require(std::sqrt(residual_squared / rhs_squared) <= 1.6e-12,
                          "independently normalized original CSR residual");
            test::require(error < 1e-9, "manufactured displacement error");
            std::cout << "elasticity n=" << n << " DOF=" << exact.size()
                      << " iterations=" << result.value->iterations
                      << " true_residual=" << result.value->relative_residual << " error=" << error
                      << " RBM_defect=" << defect << '\n';
        }
        const auto scalar = compress(
            3, {{0, 0, 2}, {1, 1, 2}, {2, 2, 2}, {0, 1, -1}, {1, 0, -1}, {1, 2, -1}, {2, 1, -1}});
        const std::array<Vec3, 3> points{{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}};
        const std::array<std::size_t, 3> indices{0, 1, 2};
        const auto space = amg_space(points, indices, 1);
        test::require(space.modes.size() == 1, "scalar constant near-nullspace");
        const auto zero = amg_cg(scalar, std::array<double, 3>{0, 0, 0}, space);
        test::require(bool(zero) && zero.value->iterations == 0, "zero load");
        test::require(!amg_cg(compress(2, {{0, 0, 1}, {1, 1, -1}}),
                              std::array<double, 2>{1, 1},
                              amg_space(points, {indices.data(), 2}, 1)),
                      "reject non-SPD diagonal");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
