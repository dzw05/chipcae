// Test-private double-double arithmetic. Compile with contraction disabled;
// explicit fma supplies the product residual on every supported platform.
#pragma once

#include <cmath>
#include <limits>

namespace exact_accum {
static_assert(std::numeric_limits<double>::is_iec559 && std::numeric_limits<double>::digits == 53);

struct DoubleDouble {
    double hi = 0;
    double lo = 0;

    DoubleDouble() = default;
    DoubleDouble(double value) : hi(value) {}
    DoubleDouble(double high, double low) : hi(high), lo(low) {}

    // Knuth's general TwoSum: no ordering assumption on a and b. The
    // transformation is exact even for subnormal sums, absent overflow.
    static DoubleDouble two_sum(double a, double b) {
        const double s = a + b;
        if (!std::isfinite(s))
            return {s, 0}; // Preserve nonfinite values for reader rejection.
        const double v = s - a;
        return {s, (a - (s - v)) + (b - v)};
    }

    // The residual is exact when representable (in particular, without
    // underflow). Unlike splitting, this also handles zero/subnormal inputs
    // without scaling or division that could manufacture NaN.
    static DoubleDouble two_product(double a, double b) {
        const double p = a * b;
        if (!std::isfinite(p))
            return {p, 0};
        return {p, std::fma(a, b, -p)};
    }

    friend DoubleDouble operator+(DoubleDouble a, DoubleDouble b) {
        const auto s = two_sum(a.hi, b.hi);
        const auto t = two_sum(a.lo, b.lo);
        const auto u = two_sum(s.lo, t.hi);
        const auto v = two_sum(s.hi, u.hi);
        // Only these two low-component additions round before normalization.
        return two_sum(v.hi, (v.lo + u.lo) + t.lo);
    }
    friend DoubleDouble operator-(DoubleDouble a, DoubleDouble b) {
        return a + DoubleDouble{-b.hi, -b.lo};
    }
    friend DoubleDouble operator*(DoubleDouble a, DoubleDouble b) {
        const auto p = two_product(a.hi, b.hi);
        if (!std::isfinite(p.hi))
            return p;
        // Include both cross terms and the low-low product. Explicit fma is
        // intentional here; implicit contraction must remain disabled.
        double residual = std::fma(a.hi, b.lo, p.lo);
        residual = std::fma(a.lo, b.hi, residual);
        residual = std::fma(a.lo, b.lo, residual);
        return two_sum(p.hi, residual);
    }
    DoubleDouble& operator+=(DoubleDouble other) { return *this = *this + other; }
    DoubleDouble& operator*=(DoubleDouble other) { return *this = *this * other; }
};
} // namespace exact_accum
