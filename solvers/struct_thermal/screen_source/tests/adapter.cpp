#include "chipcae/screen_source/case_adapter.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <iterator>
int main(int argc, char** argv) {
    Kokkos::ScopeGuard runtime;
    std::string request{std::istreambuf_iterator<char>(std::cin), {}};
    auto result = chipcae::screen_source::v1::adapt_case(request);
    if (argc == 2 && std::string(argv[1]) == "--zero") {
        bool pass = result.error.empty() && result.sources.size() == 2;
        auto zero = [&](double v) { pass = std::isfinite(v) && v == 0.0 && pass; };
        for (const auto& source : result.sources)
            zero(source.power_W);
        for (double v : result.signed_background_W)
            zero(v);
        auto integrated = chipcae::screen_source::v1::integrate({0, 80e-6, 160e-6, 240e-6, 320e-6},
                                                                {0, 80e-6, 160e-6, 240e-6},
                                                                result.layer_z_m,
                                                                result.sources);
        pass = integrated.error.empty() && integrated.source_W.size() == 24 &&
               integrated.q_vol.size() == 24 && integrated.load_moments.size() == 24 &&
               integrated.integrated_W.size() == 2 && pass;
        auto check_vector = [&](const auto& values) {
            double norm2 = 0, infinity = 0;
            for (double v : values) {
                zero(v);
                norm2 += v * v;
                infinity = std::max(infinity, std::abs(v));
            }
            zero(std::sqrt(norm2));
            zero(infinity);
        };
        check_vector(integrated.source_W);
        check_vector(integrated.integrated_W);
        check_vector(integrated.q_vol);
        check_vector(integrated.geometric_moment);
        check_vector(integrated.load_moment);
        for (const auto& moment : integrated.load_moments)
            check_vector(moment);
        std::cout << (pass ? "PASS" : "FAIL")
                  << " FR2 zero source powers, moments, q_vol and norms\n";
        return pass ? 0 : 1;
    }
    // Synthetic overlapping rectangles: 40*40 + 40*40 - 20*40 square micrometres.
    double expected = (160. * 160. - 2400.) * 40. * 1e-18;
    bool pass = result.error.empty() && result.sources.size() == 4 &&
                result.outside_spots_m3.size() == 2 &&
                std::abs(result.outside_spots_m3[0] - expected) <= 1e-12 * expected &&
                result.sources.back().power_W == 0 && result.layer_z_m.size() == 3 &&
                std::abs(result.signed_background_W[0] - .03) <= 1e-12 * .08;
    std::cout << (pass ? "PASS" : "FAIL") << " adapter overlapping union and zero support\n";
    auto integrated = chipcae::screen_source::v1::integrate(
        {0, 320e-6}, {0, 240e-6}, result.layer_z_m, result.sources);
    bool distinct = integrated.error.empty() && integrated.integrated_W.size() == 4;
    std::cout << (distinct ? "PASS" : "FAIL") << " integrate all adapted sources "
              << integrated.error << '\n';
    return pass && distinct ? 0 : 1;
}
