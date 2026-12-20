#pragma once
#include <jsoncons/json.hpp>
namespace chipcae::mesh::screen_layer_check {
// Private offline protocol, independent of production method/capability versions.
using ObjectV1 = jsoncons::json;
struct ResultV1 {
    ObjectV1 actual;
    bool rejected = false;
    std::string diagnostic;
};
ResultV1 validate(const ObjectV1&);
ResultV1 check_interfaces(const ObjectV1&);
ResultV1 compare(const ObjectV1&);
ResultV1 execute(const ObjectV1&);
ObjectV1 report(const std::string&, const ResultV1&);
} // namespace chipcae::mesh::screen_layer_check
