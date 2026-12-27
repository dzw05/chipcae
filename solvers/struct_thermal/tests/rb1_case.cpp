// RB1 first-run case constants live in one module, not scattered in the mapped
// product driver. Values are the assumed RB1 conditions (真实几何、假设工况，仅验证流程，
// 不能认定实际温度); this test pins them so a move never changes them.
#include "../src/rb1_case.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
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
    std::cout << "RB1 case constants pinned\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
