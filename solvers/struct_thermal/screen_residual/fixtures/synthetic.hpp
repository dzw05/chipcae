#pragma once
#include "chipcae/struct_thermal/screen_residual/v1.hpp"
namespace fixtures {
// Unit cube, k=1, half-cell bottom conductance=2, top effective conductance=2.
// Both reference temperatures are zero: A=[4], b=[4], x=[1].
inline auto cube() {
    return chipcae::struct_thermal::screen_residual::InputV1{};
}
// v3 ids for i-major traversal of a 2 x 3 x 4 mesh (deliberately not sorted).
inline constexpr std::array<std::size_t, 24> ids{0, 1, 2, 3, 8,  9,  10, 11, 16, 17, 18, 19,
                                                 4, 5, 6, 7, 12, 13, 14, 15, 20, 21, 22, 23};
} // namespace fixtures
