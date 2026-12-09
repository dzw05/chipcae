// Test-private scaled double-double arithmetic. Compile with contraction off.
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace exact_accum {
static_assert(std::numeric_limits<double>::is_iec559 && std::numeric_limits<double>::digits == 53);

struct DoubleDouble {
    // Value = (hi + lo) * 2^exponent, with |hi| in [.5, 1) for nonzero
    // finite values. A separate exponent keeps product residuals below 2^-1074
    // alive for subsequent cancellation/rescaling. The observer's degree-0..2
    // expressions on finite binary64 inputs fit comfortably in int exponents.
    double hi = 0;
    double lo = 0;
    int exponent = 0;

    DoubleDouble() = default;
    DoubleDouble(double value) { hi = std::isfinite(value) ? std::frexp(value, &exponent) : value; }
    DoubleDouble(double high, double low) { *this = DoubleDouble(high) + DoubleDouble(low); }

    struct Words {
        double hi;
        double lo;
    };

    // Knuth's general TwoSum, error-free including gradual underflow. The
    // callers use bounded mantissas, so its intermediate sums cannot overflow.
    static Words sum_words(double a, double b) {
        const double s = a + b;
        const double v = s - a;
        return {s, (a - (s - v)) + (b - v)};
    }

    static DoubleDouble normalized(Words words, int scale) {
        words = sum_words(words.hi, words.lo);
        if (words.hi == 0)
            return DoubleDouble(words.hi);
        DoubleDouble result(words.hi);
        result.lo = std::scalbn(words.lo, -result.exponent);
        result.exponent += scale;
        return result;
    }

    // Both frexp mantissas are binary64 numbers in [.5, 1). Their product
    // and FMA residual are normal (a nonzero residual is at least 2^-106).
    // Thus TwoProduct is error-free for ALL finite binary64 inputs, including
    // products below denorm_min and above max. Scaling back is deferred.
    static DoubleDouble two_product(double a, double b) {
        const DoubleDouble x(a), y(b);
        if (!std::isfinite(a) || !std::isfinite(b))
            return DoubleDouble(a * b);
        const double p = x.hi * y.hi;
        return normalized({p, std::fma(x.hi, y.hi, -p)}, x.exponent + y.exponent);
    }

    friend DoubleDouble operator+(DoubleDouble a, DoubleDouble b) {
        if (!std::isfinite(a.hi) || !std::isfinite(b.hi))
            return DoubleDouble(a.hi + b.hi);
        if (a.hi == 0)
            return b;
        if (b.hi == 0)
            return a;
        if (a.exponent < b.exponent)
            std::swap(a, b);
        b.hi = std::scalbn(b.hi, b.exponent - a.exponent);
        b.lo = std::scalbn(b.lo, b.exponent - a.exponent);
        const auto s = sum_words(a.hi, b.hi);
        const auto t = sum_words(a.lo, b.lo);
        const auto u = sum_words(s.lo, t.hi);
        const auto v = sum_words(s.hi, u.hi);
        return normalized({v.hi, (v.lo + u.lo) + t.lo}, a.exponent);
    }
    friend DoubleDouble operator-(DoubleDouble a, DoubleDouble b) {
        b.hi = -b.hi;
        b.lo = -b.lo;
        return a + b;
    }
    friend DoubleDouble operator*(DoubleDouble a, DoubleDouble b) {
        if (!std::isfinite(a.hi) || !std::isfinite(b.hi))
            return DoubleDouble(a.hi * b.hi);
        // Form all four products separately. In particular, never add cross
        // terms with chained FMAs whose exact residuals can underflow.
        auto p = two_product(a.hi, b.hi);
        if (a.lo != 0)
            p += two_product(a.lo, b.hi);
        if (b.lo != 0)
            p += two_product(a.hi, b.lo);
        if (a.lo != 0 && b.lo != 0)
            p += two_product(a.lo, b.lo);
        p.exponent += a.exponent + b.exponent;
        return p;
    }
    DoubleDouble& operator+=(DoubleDouble other) { return *this = *this + other; }
    DoubleDouble& operator*=(DoubleDouble other) { return *this = *this * other; }

    // Bounds for these operations are derived in test_cpp_accumulator_forward_bounds:
    // exact TwoProducts followed by bounded double-word additions, with the
    // alignment/normalization underflow floors included in mantissa units.
    // The public dump remains two binary64 components. At this boundary each
    // conversion can round an original-scale subnormal residual by <= eta/2,
    // eta=2^-1074, giving <= eta absolute serialization error. Normal-range
    // components scale exactly. Nonfinite results remain visible to the reader.
    Words components() const {
        const double high = std::scalbn(hi, exponent);
        if (!std::isfinite(high))
            return {high, 0};
        return {high, std::scalbn(lo, exponent)};
    }
};
} // namespace exact_accum
