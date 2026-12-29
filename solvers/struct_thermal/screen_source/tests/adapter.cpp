#include "chipcae/screen_source/case_adapter.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
#include <iostream>
#include <iterator>
int main() {
    Kokkos::ScopeGuard runtime;
    std::string request{std::istreambuf_iterator<char>(std::cin), {}};
    auto result = chipcae::screen_source::v1::adapt_case(request);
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
