// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>
namespace screen_mapping_gate::detail {
using I = std::int64_t;
inline I add(I a, I b) {
    I v;
    if (__builtin_add_overflow(a, b, &v))
        throw std::overflow_error("rational addition overflow");
    return v;
}
inline I mul(I a, I b) {
    I v;
    if (__builtin_mul_overflow(a, b, &v))
        throw std::overflow_error("rational multiplication overflow");
    return v;
}
struct Q {
    I n{}, d{1};
    Q(I a = 0, I b = 1) : n(a), d(b) {
        if (d == 0 || n == std::numeric_limits<I>::min() || d == std::numeric_limits<I>::min())
            throw std::overflow_error("rational range");
        if (d < 0) {
            n = -n;
            d = -d;
        }
        const I g = std::gcd(n, d);
        n /= g;
        d /= g;
    }
    double real() const { return static_cast<double>(n) / static_cast<double>(d); }
};
inline Q operator+(Q a, Q b) {
    const I g = std::gcd(a.d, b.d);
    return {add(mul(a.n, b.d / g), mul(b.n, a.d / g)), mul(a.d / g, b.d)};
}
inline Q operator-(Q a, Q b) {
    return a + Q(-b.n, b.d);
}
inline Q operator*(Q a, Q b) {
    I g = std::gcd(a.n, b.d), h = std::gcd(b.n, a.d);
    return {mul(a.n / g, b.n / h), mul(a.d / h, b.d / g)};
}
inline Q operator/(Q a, Q b) {
    return a * Q(b.d, b.n);
}
inline bool operator<(Q a, Q b) {
    return mul(a.n, b.d) < mul(b.n, a.d);
}
inline bool operator==(Q a, Q b) {
    return a.n == b.n && a.d == b.d;
}
inline bool operator<=(Q a, Q b) {
    return !(b < a);
}
} // namespace screen_mapping_gate::detail
