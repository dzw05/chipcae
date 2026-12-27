#pragma once

// RB1 first-run case: real geometry with assumed conditions. Results only validate
// the workflow and never establish actual temperatures. These values are the case
// definition, kept here so the mapped product driver carries no case literals.
// Changing any value changes the RB1 case and needs its own ruling.
#include <algorithm>
#include <array>
#include <string_view>

namespace chipcae::solvers::struct_thermal::rb1 {
// STEP assembly roles, each required exactly once.
inline constexpr std::array<std::string_view, 4> roles{"silicon", "tim", "lid", "adhesive"};
[[nodiscard]] constexpr bool is_role(std::string_view role) {
    return std::find(roles.begin(), roles.end(), role) != roles.end();
}
// Lower path between silicon and board: the air opening region material.
inline constexpr std::string_view lower_air_material_ref = "air_opening_reg";
inline constexpr double air_k_W_mK = .02551;
// Top (z max) convection; all other exterior faces are adiabatic.
inline constexpr double top_ambient_K = 298.15;
inline constexpr double top_h_W_m2K = 1000;
// Surface source on the silicon bottom face, and its acceptance: the input and the
// lid output both equal it, and every adiabatic face carries no heat flow.
inline constexpr double silicon_power_W = 30;
inline constexpr double balance_abs_W = 3e-11;
// First-run identity: only the original board and material files, by SHA-256.
// Generic mapped-product code holds no board; this gate stays exactly as strict.
inline constexpr std::string_view original_board_sha256 =
    "b133bc36c6b008b078b86be7293394e2e3bc0601663e942b5716a3bab4c678f3";
inline constexpr std::string_view original_materials_sha256 =
    "1b3e7941cfe6a801162182615468cf94896d419b25a265f67f735c637595eea5";
[[nodiscard]] constexpr bool is_original_identity(std::string_view board_sha256,
                                                  std::string_view materials_sha256) {
    return board_sha256 == original_board_sha256 && materials_sha256 == original_materials_sha256;
}
inline constexpr std::string_view qualification =
    "真实几何、假设工况，仅验证流程，不能认定实际温度";
} // namespace chipcae::solvers::struct_thermal::rb1
