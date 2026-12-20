#include "chipcae/screen_source/case_adapter.hpp"
#include "chipcae/screen_source/source_v1.hpp"

#include <Kokkos_Core.hpp>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <sys/resource.h>
using namespace chipcae::screen_source::v1;
namespace {
bool uniform_million_cells() {
    std::vector<double> axis(101);
    for (std::size_t i = 0; i < axis.size(); ++i)
        axis[i] = double(i);
    auto start = std::chrono::steady_clock::now();
    auto result = integrate(axis, axis, axis, {{"uniform", {0, 100, 0, 100, 0, 100}, 1}});
    long double sum = std::accumulate(result.source_W.begin(), result.source_W.end(), 0.L);
    const double ledger = result.integrated_W.size() == 1
                              ? result.integrated_W.front()
                              : std::numeric_limits<double>::quiet_NaN();
    std::cout << std::setprecision(17) << "cells=" << result.source_W.size()
              << " cell_sum_W=" << sum << " integrated_W=" << ledger << " wall_s="
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
              << '\n';
    return result.error.empty() && result.source_W.size() == 1000000 &&
           std::abs(sum - 1) <= 1e-12 && std::abs(ledger - 1) <= 1e-12;
}
} // namespace

int main(int argc, char**) {
    Kokkos::ScopeGuard runtime;
    if (argc > 1) {
        const bool pass = uniform_million_cells();
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) != 0)
            return 1;
        std::cout << "peak_process_RSS_KiB=" << usage.ru_maxrss << " swaps=" << usage.ru_nswap
                  << " exchange_bytes=0 eligible=false\n";
        return pass ? 0 : 1;
    }
    int failures = 0;
    auto check = [&](bool pass, const char* name) {
        std::cout << (pass ? "PASS " : "FAIL ") << name << '\n';
        failures += !pass;
    };
    // Integer micrometre geometry; moments independently hand-integrated.
    const std::vector<double> x{0, 80e-6, 160e-6, 240e-6, 320e-6};
    const std::vector<double> y{0, 80e-6, 160e-6, 240e-6};
    const std::vector<double> z{0, 40e-6, 80e-6};
    const std::vector<Source> sources{{"D1", {0, 160e-6, 0, 160e-6, 40e-6, 80e-6}, .05},
                                      {"S1", {21e-6, 61e-6, 33e-6, 73e-6, 40e-6, 80e-6}, .03},
                                      {"D2", {160e-6, 320e-6, 0, 160e-6, 40e-6, 80e-6}, 0}};
    auto r = integrate(x, y, z, sources);
    check(r.error.empty() && r.source_W.size() == 24 && r.q_vol.size() == 24,
          "continuous cell arrays");
    check(r.integrated_W.size() == 3 && r.support_m3.size() == 3,
          "per-source ledger includes zero watt support");
    check(std::abs(std::accumulate(r.source_W.begin(), r.source_W.end(), 0.) - .08) <= 1e-12 * .08,
          "N0 total conservation");
    const std::array<double, 3> geom{5.23e-6, 5.59e-6, 4.80e-6};
    const std::array<double, 3> load{5.20e-6, 5.20e-6, 4.80e-6};
    for (std::size_t a = 0; a < 3; ++a)
        std::cout << "UNVERIFIED moment component=" << a
                  << " geometric_delta=" << r.geometric_moment[a] - geom[a]
                  << " load_delta=" << r.load_moment[a] - load[a] << '\n';
    // 2 x 3 x 4: each isolated unit source identifies one of all 24 indices.
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 2; ++i)
            for (int k = 0; k < 4; ++k) {
                const auto c = static_cast<std::size_t>((j * 2 + i) * 4 + k);
                auto indexed = integrate({0, 1, 2},
                                         {0, 1, 2, 3},
                                         {0, 1, 2, 3, 4},
                                         {{"unit",
                                           {double(i),
                                            double(i + 1),
                                            double(j),
                                            double(j + 1),
                                            double(k),
                                            double(k + 1)},
                                           1}});
                bool correct = indexed.source_W.size() == 24;
                for (std::size_t n = 0; n < indexed.source_W.size(); ++n)
                    correct = correct && indexed.source_W[n] == (n == c ? 1. : 0.);
                check(correct, "2x3x4 index including (1,0,0)=4");
            }
    for (const auto& axes : std::vector<std::vector<double>>{{0, 1, 2}, {0, .25, .75, 1, 2}}) {
        for (const auto& ss :
             std::vector<std::vector<Source>>{{},
                                              {{"zero", {0, 1, 0, 1, 0, 1}, 0}},
                                              {{"edge", {0, 1, 0, 1, 0, 1}, 2}},
                                              {{"eccentric", {.25, .75, .25, .75, 0, 1}, 2}},
                                              {{"background", {0, 1, 0, 1, 0, 1}, 1},
                                               {"overlap1", {.25, .75, 0, 1, 0, 1}, 2},
                                               {"overlap2", {.5, 1, 0, 1, 0, 1}, 3}}}) {
            auto v = integrate(axes, axes, {0, 1}, ss);
            double expected = 0;
            for (const auto& s : ss)
                expected += s.power_W;
            double actual = std::accumulate(v.source_W.begin(), v.source_W.end(), 0.);
            bool pass = v.source_W.size() == (axes.size() - 1) * (axes.size() - 1);
            pass = pass &&
                   (expected == 0 ? actual == 0 : std::abs(actual - expected) <= 1e-12 * expected);
            for (std::size_t n = 0; n < v.source_W.size(); ++n)
                if (expected == 0)
                    pass = pass && v.source_W[n] == 0;
            check(pass, "edge/overlap/eccentric/zero/changed axes conservation");
        }
    }
    for (auto bad : std::vector<std::vector<double>>{{},
                                                     {0},
                                                     {0, 0},
                                                     {1, 0},
                                                     {0, std::numeric_limits<double>::infinity()},
                                                     {0, std::numeric_limits<double>::quiet_NaN()}})
        check(!integrate(bad, {0, 1}, {0, 1}, {}).error.empty(), "reject invalid axis");
    for (auto bounds : std::vector<std::array<double, 6>>{{0, 0, 0, 1, 0, 1}, {-1, 1, 0, 1, 0, 1}})
        check(!integrate({0, 1}, {0, 1}, {0, 1}, {{"bad", bounds, 1}}).error.empty(),
              "reject zero volume or out-of-domain support");
    check(uniform_million_cells(), "million-cell injected power and per-source ledger");
    const std::vector<double> unit{0, 1};
    const std::array<double, 6> box{0, 1, 0, 1, 0, 1};
    check(!integrate(unit, unit, unit, {{"dup", box, 1}, {"dup", box, 1}}).error.empty(),
          "reject genuinely duplicate source IDs");
    check(
        !integrate({0, 1e-12}, unit, unit, {{"tiny", {0, 1e-12, 0, 1, 0, 1}, 1e300}}).error.empty(),
        "reject density overflow with finite power and positive cell volume");
    check(!integrate(unit, unit, unit, {{"a", box, 1e308}, {"b", box, 1e308}}).error.empty(),
          "reject accumulated cell power overflow");
    check(
        !integrate({-4, 4}, unit, unit, {{"off-center", {2, 3, 0, 1, 0, 1}, 1e308}}).error.empty(),
        "reject geometric moment overflow with finite grid load");
    check(!integrate({0, 6}, unit, unit, {{"edge", box, 1e308}}).error.empty(),
          "reject grid load overflow with finite geometric moment");
    check(!integrate({2, 3, 4},
                     unit,
                     unit,
                     {{"left", {2, 3, 0, 1, 0, 1}, 4e307}, {"right", {3, 4, 0, 1, 0, 1}, 4e307}})
               .error.empty(),
          "reject accumulated moment overflow across finite cells");
    return failures ? 1 : 0;
}
