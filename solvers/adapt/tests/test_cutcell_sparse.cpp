#include "chipcae/adapt/cutcell/vem1.hpp"
#include "common.hpp"
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        // The exact cancellation is delta*x for binary delta. Long-double
        // products alone lose digits before the two almost equal terms cancel.
        const double delta = std::ldexp(1., -30);
        const auto cancellation =
            compress(2, {{0, 0, 1}, {0, 1, -1}, {1, 0, -1}, {1, 1, 1 + delta}});
        const auto product = cancellation.multiply(std::array<double, 2>{.1, .1});
        const double expected = std::ldexp(.1, -30);
        test::require(std::abs(product[1] / expected - 1) < 1e-14,
                      "CSR dot products retain accuracy under affine cancellation");
        const auto cancellation_solve = pcg(cancellation, std::array<double, 2>{0, expected});
        test::require(bool(cancellation_solve), cancellation_solve.error.c_str());
        for (double x : cancellation_solve.value->x)
            test::close(x, .1, "analytic nearly singular constant solution");
        // IC(0) is an exact Cholesky factor for an SPD tridiagonal matrix.
        // A*[1,...,1] = [1,0,...,0,1], independent of the solver.
        constexpr std::size_t n = 100;
        std::vector<Triplet> entries;
        for (std::size_t i = 0; i < n; ++i) {
            entries.push_back({i, i, 2});
            if (i > 0)
                entries.push_back({i, i - 1, -1});
            if (i + 1 < n)
                entries.push_back({i, i + 1, -1});
        }
        std::vector<double> rhs(n);
        rhs.front() = rhs.back() = 1;
        const auto solution = pcg(compress(n, entries), rhs);
        test::require(bool(solution), solution.error.c_str());
        for (double x : solution.value->x)
            test::close(x, 1, "analytic tridiagonal solution");
        test::require(solution.value->iterations <= 2,
                      "IC(0) must exactly precondition a tridiagonal SPD system");
        // With a complete coarse basis the balanced correction is the exact
        // inverse, even when IC(0) drops fill on a 2-D five-point stencil.
        constexpr std::size_t side = 5, total = side * side;
        std::vector<Triplet> grid_entries;
        std::vector<double> grid_rhs(total);
        for (std::size_t y = 0; y < side; ++y)
            for (std::size_t x = 0; x < side; ++x) {
                const auto i = y * side + x;
                grid_entries.push_back({i, i, 4});
                std::size_t neighbours = 0;
                for (auto j : {x > 0 ? i - 1 : total,
                               x + 1 < side ? i + 1 : total,
                               y > 0 ? i - side : total,
                               y + 1 < side ? i + side : total})
                    if (j < total) {
                        grid_entries.push_back({i, j, -1});
                        ++neighbours;
                    }
                grid_rhs[i] = 4 - static_cast<double>(neighbours);
            }
        auto grid = compress(total, grid_entries);
        for (std::size_t i = 0; i < total; ++i) {
            grid.coarse_modes.emplace_back(total, 0);
            grid.coarse_modes.back()[i] = 1;
        }
        const auto coarse_solve = pcg(grid, grid_rhs);
        test::require(bool(coarse_solve), coarse_solve.error.c_str());
        for (double x : coarse_solve.value->x)
            test::close(x, 1, "analytic grid solution");
        test::require(coarse_solve.value->iterations <= 2,
                      "complete balanced coarse space must invert the operator exactly");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
