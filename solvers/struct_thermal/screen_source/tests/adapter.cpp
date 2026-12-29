#include "chipcae/screen_source/case_adapter.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
#include <iostream>
#include <iterator>
#include <string_view>
namespace {
// Zero package power: every adapted source is +0 W and the discretized field stays exactly zero.
int zero_path(const std::string& request) {
    auto result = chipcae::screen_source::v1::adapt_case(request);
    bool adapted = result.error.empty() && result.sources.size() == 2;
    for (const auto& s : result.sources)
        adapted = adapted && s.power_W == 0 && !std::signbit(s.power_W);
    for (double b : result.signed_background_W)
        adapted = adapted && b == 0;
    std::cout << (adapted ? "PASS" : "FAIL") << " zero package adapts to +0 W sources "
              << result.error << '\n';
    if (!adapted)
        return 1;
    auto r = chipcae::screen_source::v1::integrate(
        {0, 320e-6}, {0, 240e-6}, result.layer_z_m, result.sources);
    bool field = r.error.empty() && r.integrated_W.size() == 2 && !r.q_vol.empty() &&
                 r.q_vol.size() == r.source_W.size();
    double norm = 0;
    for (double w : r.integrated_W)
        field = field && w == 0;
    for (std::size_t c = 0; field && c < r.q_vol.size(); ++c) {
        field = std::isfinite(r.q_vol[c]) && r.q_vol[c] == 0 && r.source_W[c] == 0;
        norm += std::abs(r.q_vol[c]);
    }
    for (std::size_t a = 0; a < 3; ++a)
        field = field && r.geometric_moment[a] == 0 && r.load_moment[a] == 0;
    field = field && norm == 0;
    std::cout << (field ? "PASS" : "FAIL") << " zero package integrates to finite zero q_vol "
              << r.error << '\n';
    return field ? 0 : 1;
}
} // namespace
int main(int argc, char** argv) {
    Kokkos::ScopeGuard runtime;
    std::string request{std::istreambuf_iterator<char>(std::cin), {}};
    if (argc > 1 && std::string_view(argv[1]) == "zero")
        return zero_path(request);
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
