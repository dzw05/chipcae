#include "../internal/types.hpp"

#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>

namespace {
using namespace chipcae::screen_compare::internal;

// Sample at stage boundaries only. The external process monitor owns the
// lifetime high-water mark, including startup and teardown.
Value resident_bytes() {
#if defined(__linux__)
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with("VmRSS:"))
            return std::stoull(line.substr(6)) * 1024;
    }
#endif
    return Value::null();
}
} // namespace

int main(int argc, char** argv) {
    const bool profile = argc == 2 && std::string_view(argv[1]) == "--profile";
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    auto stage = [&](std::string_view name) {
        if (!profile)
            return;
        auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
        std::cerr << canonical_bytes(object({{"stage", name},
                                             {"wall_ns", elapsed.count()},
                                             {"rss_bytes", resident_bytes()}}))
                  << '\n';
        start = Clock::now();
    };
    std::string request;
    std::array<char, 16384> buffer;
    while (std::cin && request.size() <= 32 * 1024 * 1024) {
        std::cin.read(buffer.data(), buffer.size());
        request.append(buffer.data(), static_cast<std::size_t>(std::cin.gcount()));
    }
    stage("read");
    auto result = dispatch(request, stage);
    stage("evaluate");
    emit_canonical(result, std::cout);
    std::cout << '\n' << std::flush;
    stage("write");
    return std::cout ? 0 : 1;
}
