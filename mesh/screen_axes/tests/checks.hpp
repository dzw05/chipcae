#pragma once

#include "golden.hpp"

#include <bit>
#include <chrono>
#include <cmath>
#include <iostream>
#include <source_location>
#include <string_view>
#include <sys/resource.h>

namespace acceptance {
using namespace chipcae::mesh::screen_axes::v1;
using fixture::coverage_input;
using fixture::coverage_seed;
using fixture::um;
using Id = std::int64_t;
using Size = std::uint64_t;

struct Check {
    int count = 0;
    void operator()(bool ok,
                    const std::string& message,
                    std::source_location where = std::source_location::current()) {
        ++count;
        if (!ok)
            throw std::runtime_error(message + " at line " + std::to_string(where.line()));
    }
};

struct Suite {
    int failures = 0;

    template <class Test>
    void run(const std::string& name, Size input_size, Test test) {
        const auto start = std::chrono::steady_clock::now();
        Check check;
        std::string failure;
        try {
            test(check);
            if (!check.count)
                throw std::runtime_error("no assertions executed");
        } catch (const std::exception& e) {
            ++failures;
            failure = e.what();
        }
        const auto elapsed = std::chrono::steady_clock::now() - start;
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) != 0)
            throw std::runtime_error("getrusage failed");
        std::cout << name << '\t' << (failure.empty() ? "PASS" : "FAIL") << '\t' << input_size
                  << '\t' << check.count << '\t'
                  << std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count() << '\t'
                  << usage.ru_maxrss * 1024L << '\t' << failure << std::endl;
    }
};

template <class T>
T success(Check& check,
          Result<T> result,
          std::source_location where = std::source_location::current()) {
    const auto* error = std::get_if<Error>(&result);
    check(!error, error ? "expected success, got " + error->code + " " + error->field : "", where);
    return std::get<T>(std::move(result));
}

template <class T>
void rejected(Check& check, const Result<T>& result, std::string_view code) {
    const auto* error = std::get_if<Error>(&result);
    check(error != nullptr, "expected rejection");
    check(error->code == code, "expected " + std::string(code) + ", got " + error->code);
}

inline bool exact(double a, double b) {
    return std::bit_cast<Size>(a) == std::bit_cast<Size>(b);
}

inline void
check_axis(Check& check, const std::vector<double>& actual, const std::vector<double>& expected) {
    check(actual.size() == expected.size(), "axis length");
    for (std::size_t n = 0; n < actual.size(); ++n) {
        check(std::isfinite(actual[n]) && (n == 0 || actual[n] > actual[n - 1]), "axis order");
        check(exact(actual[n], expected[n]), "axis coordinate " + std::to_string(n));
    }
}
} // namespace acceptance
