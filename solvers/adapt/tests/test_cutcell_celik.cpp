#include "chipcae/adapt/stop.hpp"
#include "common.hpp"
using namespace chipcae::adapt;
int main() {
    try {
        const GciPolicy policy{2., .5, 1e-10, 16.};
        for (const auto& counts : {std::array<std::size_t, 3>{1, 8, 64},
                                   std::array<std::size_t, 3>{1, 8, 27},
                                   std::array<std::size_t, 3>{8, 27, 125}})
            for (double p : {.5, 2., 4., 8.}) {
                // Analytic sequence Q(h)=3+.3*h^p; only known powers set expectations.
                std::array<double, 3> q{};
                for (std::size_t i = 0; i < 3; ++i)
                    q[i] = 3 + .3 * std::pow(static_cast<double>(counts[i]), -p / 3);
                const auto result = gci(q, counts, q.back(), policy);
                // Section 8.6 still rejects R>=1 even if unequal refinement
                // ratios make an analytic convergent error produce that R.
                if (std::abs(q[2] - q[1]) >= std::abs(q[1] - q[0])) {
                    test::require(!result && result.error == "divergent window (R>=1)",
                                  "Celik verification does not bypass section 8.6");
                    continue;
                }
                test::require(bool(result), result.error.c_str());
                test::require(std::abs(result.value->observed_order - p) < 1e-7,
                              "analytic unequal-ratio Richardson order");
            }
        const std::array<std::size_t, 3> counts{1, 8, 64};
        std::array<double, 3> q{};
        for (std::size_t i = 0; i < 3; ++i)
            q[i] = 3 + .3 * std::pow(static_cast<double>(counts[i]), -20. / 3);
        const auto outside = gci(q, counts, q.back(), policy);
        test::require(!outside &&
                          outside.error == "monotone Richardson order outside declared range",
                      "p=20 remains outside the unchanged declared bracket");
        std::cout << "Celik constant/unequal-ratio analytic orders passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
