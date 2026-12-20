#pragma once

#include "subject.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace acceptance {
inline void require(bool condition, std::string_view why) {
    if (!condition)
        throw std::runtime_error(std::string(why));
}

// Check exact binding and serialization of binary64 inputs, never solver accuracy.
inline bool same_bits(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

struct Suite {
    int runs = 0, failures = 0;
    template <class F>
    void test(const std::string& name, F body) {
        ++runs;
        try {
            body();
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL " << name << " - " << e.what() << '\n';
        }
    }
};

Plan two_cells();
void validation(Suite&);
void scenarios_test(Suite&);
void oracle_test(Suite&);
void check_physics(const Plan&, const Row&);
void check_comparisons(const Row& sparse, const Row& other);
} // namespace acceptance
