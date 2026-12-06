// Frozen scalar reference from 396d7464 (before planar copper support).
// Only namespaces and the local product-header include were changed.
#pragma once

#include "vem_prism_k2.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace chipcae::fem::pre_copper_detail::k2 {
inline bool finite(std::span<const double> x) {
    return std::all_of(x.begin(), x.end(), [](double v) { return std::isfinite(v); });
}
inline bool valid(const K2Matrix& a) {
    return (a.rows == 0 || a.cols <= std::numeric_limits<std::size_t>::max() / a.rows) &&
           a.values.size() == a.rows * a.cols && finite(a.values);
}
inline K2Matrix multiply(const K2Matrix& a, const K2Matrix& b) {
    K2Matrix c(a.rows, b.cols);
    for (std::size_t i = 0; i < a.rows; ++i) {
        for (std::size_t k = 0; k < a.cols; ++k) {
            for (std::size_t j = 0; j < b.cols; ++j) {
                c(i, j) += a(i, k) * b(k, j);
            }
        }
    }
    return c;
}
inline K2Matrix transpose(const K2Matrix& a) {
    K2Matrix b(a.cols, a.rows);
    for (std::size_t i = 0; i < a.rows; ++i) {
        for (std::size_t j = 0; j < a.cols; ++j) {
            b(j, i) = a(i, j);
        }
    }
    return b;
}
inline K2Matrix identity(std::size_t n) {
    K2Matrix a(n, n);
    for (std::size_t i = 0; i < n; ++i) {
        a(i, i) = 1.0;
    }
    return a;
}
// Scaled partial pivoting; used only for small local polynomial/cell systems.
// A failed factorization is returned to the caller, never regularized silently.
inline std::optional<K2Matrix> solve(K2Matrix a, K2Matrix b) {
    if (!valid(a) || !valid(b) || a.rows == 0 || a.rows != a.cols || b.rows != a.rows) {
        return std::nullopt;
    }
    const std::size_t n = a.rows;
    constexpr double kPivotTolerance = 128.0 * std::numeric_limits<double>::epsilon();
    std::vector<double> scale(n);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            scale[i] = std::max(scale[i], std::abs(a(i, j)));
        }
        if (!(scale[i] > 0.0)) {
            return std::nullopt;
        }
    }
    for (std::size_t k = 0; k < n; ++k) {
        std::size_t pivot = k;
        for (std::size_t i = k + 1; i < n; ++i) {
            if (std::abs(a(i, k)) / scale[i] > std::abs(a(pivot, k)) / scale[pivot]) {
                pivot = i;
            }
        }
        if (!(std::abs(a(pivot, k)) > kPivotTolerance * scale[pivot])) {
            return std::nullopt;
        }
        if (pivot != k) {
            for (std::size_t j = 0; j < n; ++j) {
                std::swap(a(pivot, j), a(k, j));
            }
            for (std::size_t j = 0; j < b.cols; ++j) {
                std::swap(b(pivot, j), b(k, j));
            }
            std::swap(scale[pivot], scale[k]);
        }
        for (std::size_t i = k + 1; i < n; ++i) {
            const double factor = a(i, k) / a(k, k);
            for (std::size_t j = k + 1; j < n; ++j) {
                a(i, j) -= factor * a(k, j);
            }
            for (std::size_t j = 0; j < b.cols; ++j) {
                b(i, j) -= factor * b(k, j);
            }
        }
    }
    for (std::size_t i = n; i-- > 0;) {
        for (std::size_t j = 0; j < b.cols; ++j) {
            for (std::size_t k = i + 1; k < n; ++k) {
                b(i, j) -= a(i, k) * b(k, j);
            }
            b(i, j) /= a(i, i);
        }
    }
    if (!finite(b.values)) {
        return std::nullopt;
    }
    return b;
}
inline K2Point add(K2Point a, const K2Point& b, double factor = 1.0) {
    for (std::size_t d = 0; d < 3; ++d) {
        a[d] += factor * b[d];
    }
    return a;
}
inline K2Point scaled(K2Point a, double factor) {
    for (auto& x : a) {
        x *= factor;
    }
    return a;
}
inline double dot(const K2Point& a, const K2Point& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline K2Point cross(const K2Point& a, const K2Point& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
inline double norm(const K2Point& a) {
    return std::sqrt(dot(a, a));
}
} // namespace chipcae::fem::pre_copper_detail::k2
