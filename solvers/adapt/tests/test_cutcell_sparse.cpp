#include "chipcae/adapt/cutcell/vem1.hpp"
#include "common.hpp"
using namespace chipcae::adapt::cutcell;
int main() {
    try {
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
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
