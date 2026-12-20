// SPDX-License-Identifier: Apache-2.0
// Independent binary64 boundary vectors for Python acceptance tests, not a backend.
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>

int main() {
    static_assert(sizeof(double) == sizeof(std::uint64_t));
    static_assert(std::numeric_limits<double>::is_iec559);
    constexpr std::array limits{3e-10, 1e-8, 1e-9, 1e-6, 1e-5, 1e-12, 1.8, 0.1};
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10) << '[';
    bool first = true;
    for (const auto value : limits) {
        for (const auto adjacent :
             {std::nextafter(value, 0.0),
              value,
              std::nextafter(value, std::numeric_limits<double>::infinity())}) {
            if (!first) {
                std::cout << ',';
            }
            first = false;
            std::cout << "{\"value\":" << adjacent << ",\"bits\":\"" << std::hex
                      << std::bit_cast<std::uint64_t>(adjacent) << std::dec << "\"}";
        }
    }
    std::cout << "]\n";
}
