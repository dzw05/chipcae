// Frozen geometry helper from 396d7464 (before planar copper support).
// Only the namespace was changed.
#pragma once

#include <cmath>
#include <cstddef>
#include <span>
#include <utility>

namespace chipcae::solve::pre_copper_product {

// Geometric footprint area: half the absolute shoelace sum.
// The raw sum is twice the signed area and must not be used as an area.
template <class Point2>
double footprint_area(std::span<const Point2> footprint) {
    long double sum = 0.0L;
    const std::size_t n = footprint.size();
    for (std::size_t j = 0; j < n; ++j) {
        const auto& a = footprint[j];
        const auto& b = footprint[(j + 1) % n];
        sum += static_cast<long double>(a[0]) * static_cast<long double>(b[1]) -
               static_cast<long double>(a[1]) * static_cast<long double>(b[0]);
    }
    return static_cast<double>(std::abs(sum) / 2.0L);
}

// Shape regularity used by the 1% eta door. A square of side h has area
// h^2 and eta = 1, matching the Hex27 assignment eta = 1.
inline double regularity_eta(double area, double h) {
    return area / (h * h);
}

} // namespace chipcae::solve::pre_copper_product
