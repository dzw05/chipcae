#include "chipcae/adapt/cutcell/direct.hpp"
#include "common.hpp"

#include <algorithm>
#include <numeric>
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        // A shuffled, diagonally scaled 3-D Dirichlet Laplacian. The analytic
        // solution is nonconstant; omitted fill or a reversed permutation fails.
        constexpr std::size_t side = 9, n = side * side * side;
        std::vector<Triplet> entries;
        std::vector<double> exact(n), scale(n);
        const auto perm = [](std::size_t i) { return (i * 137) % n; };
        for (std::size_t i = 0; i < n; ++i) {
            exact[perm(i)] = std::sin(static_cast<double>(i) * .17) + .3;
            scale[perm(i)] = std::pow(10., static_cast<double>(i % 7) - 3);
        }
        for (std::size_t i = 0; i < n; ++i) {
            const auto row = perm(i);
            entries.push_back({row, row, 6 * scale[row] * scale[row]});
            for (std::size_t stride : {std::size_t{1}, side, side * side}) {
                const auto coordinate = (i / stride) % side;
                for (auto j :
                     {coordinate > 0 ? i - stride : n, coordinate + 1 < side ? i + stride : n})
                    if (j < n)
                        entries.push_back({row, perm(j), -scale[row] * scale[perm(j)]});
            }
        }
        const auto matrix = compress(n, entries);
        const auto rhs = matrix.multiply(exact);
        const auto solved = sparse_direct(matrix, rhs);
        test::require(bool(solved), solved.error.c_str());
        for (std::size_t i = 0; i < n; ++i)
            test::require(std::abs(solved.value->x[i] - exact[i]) < 1e-8,
                          "manufactured sparse SPD solution");
        test::require(solved.value->relative_residual <= 1.6e-12, "true direct residual");
        long double residual_squared = 0, rhs_squared = 0;
        for (std::size_t i = 0; i < n; ++i) {
            long double residual = rhs[i];
            for (auto k = matrix.offsets[i]; k < matrix.offsets[i + 1]; ++k)
                residual -= matrix.values[k] * solved.value->x[matrix.columns[k]];
            residual_squared += residual * residual;
            rhs_squared += static_cast<long double>(rhs[i]) * rhs[i];
        }
        test::require(std::sqrt(residual_squared / rhs_squared) <= 1.6e-12,
                      "independent residual of returned extended iterate");
        const auto zero = sparse_direct(matrix, std::vector<double>(n));
        test::require(bool(zero), zero.error.c_str());
        const double delta = std::ldexp(1., -30);
        const auto thin = compress(2, {{0, 0, 1}, {0, 1, -1}, {1, 0, -1}, {1, 1, 1 + delta}});
        const auto accurate = sparse_direct(thin, std::array<double, 2>{0, std::ldexp(.1, -30)});
        test::require(bool(accurate), accurate.error.c_str());
        for (double x : accurate.value->x)
            test::close(x, .1, "ill-conditioned analytic SPD solution");
        test::require(
            !sparse_direct(compress(2, {{0, 0, 1}, {1, 1, -1}}), std::array<double, 2>{1, 1}),
            "indefinite matrix fails");
        test::require(!sparse_direct(compress(2, {{0, 0, 1}, {1, 1, 1}, {0, 1, .2}}),
                                     std::array<double, 2>{1, 1}),
                      "asymmetric matrix fails");
        std::cout << "direct manufactured grid n=" << n
                  << " residual=" << solved.value->relative_residual << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
