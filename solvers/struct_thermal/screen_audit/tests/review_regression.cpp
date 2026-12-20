#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <cmath>
#include <iostream>
using namespace chipcae::solvers::struct_thermal::screen_audit::v1;
int main() {
    const auto top = recover_boundary(6, 1e16, 1, 1, 300, 300, 300);
    if (std::abs(top.out_W - 1) > .002) {
        std::cerr << "high contrast top recovery: " << top.out_W;
        return 1;
    }
    StructuredProductionViewV1 v{};
    v.order_json =
        R"({"grid":"jik","directions":["-x","+x","-y","+y","-z","+z"],"precision":"binary64","rounding":"nearest","sum":"compensated"})";
    v.mg_json = R"({"pc":"none","arrays":[]})";
    v.binding_json = R"({"attempt_id":"regression","native_version":"test/1"})";
    v.directions = {0, 1, 2, 3, 4, 5};
    if (validate_metadata(v))
        return 2;
    v.directions = {1, 0, 2, 3, 4, 5};
    if (!validate_metadata(v))
        return 3;
    v.directions = {0, 1, 2, 3, 4, 5};
    v.binding_json = "{}";
    if (!validate_metadata(v))
        return 4;
    v.order_json = "{}";
    if (!validate_metadata(v))
        return 5;
}
