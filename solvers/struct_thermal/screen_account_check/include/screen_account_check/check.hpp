#pragma once
#include <jsoncons/json.hpp>

namespace screen_account_check {
// Leaf-only, versioned synthetic protocol. Never a production capability entry.
using Json = jsoncons::json;
struct Report {
    Json value;
    bool rejected = false;
};
Report check(const Json& fixture);
} // namespace screen_account_check
