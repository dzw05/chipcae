// RB1 first-run case constants live in one module, not scattered in the mapped
// product driver. Values are the assumed RB1 conditions (真实几何、假设工况，仅验证流程，
// 不能认定实际温度); this test pins them so a move never changes them.
#include "../src/rb1_case.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace rb1 = chipcae::solvers::struct_thermal::rb1;
namespace {
void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace
int main() try {
    check(rb1::roles.size() == 4 && rb1::roles[0] == "silicon" && rb1::roles[1] == "tim" &&
              rb1::roles[2] == "lid" && rb1::roles[3] == "adhesive",
          "RB1 STEP roles");
    check(rb1::is_role("lid") && !rb1::is_role("board") && !rb1::is_role(""), "RB1 role lookup");
    check(rb1::lower_air_material_ref == std::string_view("air_opening_reg") &&
              rb1::air_k_W_mK == .02551,
          "RB1 lower air path");
    check(rb1::top_ambient_K == 298.15 && rb1::top_h_W_m2K == 1000, "RB1 top convection");
    check(rb1::silicon_power_W == 30 && rb1::balance_abs_W == 3e-11, "RB1 30 W acceptance");
    check(rb1::qualification ==
              std::string_view("真实几何、假设工况，仅验证流程，不能认定实际温度"),
          "RB1 qualification label");
    // RB1 first run accepts only the original board and material files.
    constexpr std::string_view board =
        "b133bc36c6b008b078b86be7293394e2e3bc0601663e942b5716a3bab4c678f3";
    constexpr std::string_view materials =
        "1b3e7941cfe6a801162182615468cf94896d419b25a265f67f735c637595eea5";
    check(rb1::original_board_sha256 == board && rb1::original_materials_sha256 == materials,
          "RB1 original identity digests");
    check(rb1::is_original_identity(board, materials), "RB1 original identity accepted");
    std::string other_board(board), other_materials(materials);
    other_board.back() = '4';
    other_materials.back() = '6';
    check(!rb1::is_original_identity(other_board, materials) &&
              !rb1::is_original_identity(board, other_materials) &&
              !rb1::is_original_identity(materials, board) && !rb1::is_original_identity("", "") &&
              !rb1::is_original_identity(
                  "B133BC36C6B008B078B86BE7293394E2E3BC0601663E942B5716A3BAB4C678F3", materials),
          "RB1 identity mismatch rejected");
    std::cout << "RB1 case constants pinned\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
