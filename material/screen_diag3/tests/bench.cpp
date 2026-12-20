#include <Kokkos_Core.hpp>
#include <chipcae/material/screen_diag3/v1.hpp>
#include <chrono>
#include <iostream>
#include <sys/resource.h>
int main(int argc, char** argv) {
    Kokkos::ScopeGuard kokkos(argc, argv);
    std::size_t n = argc > 1 ? std::stoull(argv[1]) : 5000;
    std::vector<std::array<double, 3>> tensors(n, {1.75, 1.75, 1.75});
    auto start = std::chrono::steady_clock::now();
    auto out = chipcae::material::screen_diag3::v1::check_tensors(tensors, 1.5, 2.0);
    std::size_t failures = 0;
    for (auto v : out)
        failures += v == 0;
    auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    std::cout << "cells=" << n << " wall_s=" << elapsed << " peak_rss_kib=" << usage.ru_maxrss
              << " exchange_bytes=" << n * (3 * sizeof(double) + sizeof(unsigned char))
              << " failures=" << failures << " eligible=false\n";
    return failures ? 1 : 0;
}
