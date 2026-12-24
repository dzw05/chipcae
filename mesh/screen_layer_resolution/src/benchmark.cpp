#include "chipcae/mesh/screen_layer_resolution/v1.hpp"

#include <Kokkos_Core.hpp>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <sys/resource.h>
namespace api = chipcae::mesh::screen_layer_resolution::v1;
template <class T>
T need(api::Expected<T> value) {
    if (auto* e = std::get_if<api::Error>(&value))
        throw std::runtime_error(e->path + ": " + e->reason);
    return std::get<T>(std::move(value));
}
int main(int argc, char** argv) {
    try {
        Kokkos::ScopeGuard runtime(argc, argv);
        const int n = argc > 1 ? std::stoi(argv[1]) : 16;
        if (n < 1 || n > 256)
            throw std::runtime_error("resolution must be 1..256");
        using Clock = std::chrono::steady_clock;
        auto start = Clock::now();
        api::Input in;
        double step = 1.0 / n;
        in.layers = {{"lower", "m", .5, step, step}, {"upper", "m", .5, step / 2, step / 2}};
        auto m = need(api::build_layers(in));
        auto layers = Clock::now();
        auto f = need(api::build_interfaces(m));
        auto interfaces = Clock::now();
        api::ThermalInput t;
        auto s = need(api::solve_candidate(m, f, t));
        auto solve = Clock::now();
        auto a = need(api::audit(m, f, t, s));
        auto finish = Clock::now();
        auto seconds = [](auto lo, auto hi) {
            return std::chrono::duration<double>(hi - lo).count();
        };
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) != 0)
            throw std::runtime_error("getrusage failed");
#if defined(__APPLE__)
        const char* platform = "APPLE";
        const char* unit = "B";
        auto rss = usage.ru_maxrss;
#else
        const char* platform = "linux";
        const char* unit = "KiB";
        auto rss = usage.ru_maxrss * 1024;
#endif
        std::cout << "cells=" << m.cells << " subfaces=" << f.faces.size()
                  << " solution_exchange_B="
                  << s.temperature_K.size() * sizeof(api::Temperature) +
                         s.powers.size() * sizeof(api::FacePower) +
                         s.lateral_face_K.size() * sizeof(std::array<api::Temperature, 4>)
                  << " layers_s=" << seconds(start, layers)
                  << " interfaces_s=" << seconds(layers, interfaces)
                  << " solve_s=" << seconds(interfaces, solve)
                  << " audit_s=" << seconds(solve, finish) << " platform=" << platform
                  << " ru_maxrss_raw=" << usage.ru_maxrss << " raw_unit=" << unit
                  << " rss_B=" << rss << " synthetic_ok=" << a.synthetic_ok
                  << " eligible=false full_chain_RSS=UNVERIFIED\n";
        return a.synthetic_ok ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
