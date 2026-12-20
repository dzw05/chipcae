#pragma once
#include <array>
#include <cstddef>

namespace acceptance::fixtures {
// Hand-transcribed from the synthetic non-square-index vector (nx=2, ny=3, nz=4).
inline constexpr std::array<std::size_t, 24> prototype_of_cv{
    0, 1, 2, 3, 12, 13, 14, 15, 4, 5, 6, 7, 16, 17, 18, 19, 8, 9, 10, 11, 20, 21, 22, 23};
inline constexpr std::array<std::size_t, 24> cv_of_prototype{
    0, 1, 2, 3, 8, 9, 10, 11, 16, 17, 18, 19, 4, 5, 6, 7, 12, 13, 14, 15, 20, 21, 22, 23};

// Unit area, unit k, dz=1, h=2. G=1, B_bottom=2, B_top=1.
// Original rows [3,-1], [-1,2]. External temperatures equal the reference.
struct Product {
    std::array<double, 2> x, ax_W;
};
inline constexpr Product products[]{
    {{1, 0}, {3, -1}},
    {{0, 1}, {-1, 2}},
    {{1, 2}, {1, 3}},
    {{-1, -2}, {-1, -3}},
    {{0, 0}, {0, 0}},
};
} // namespace acceptance::fixtures
