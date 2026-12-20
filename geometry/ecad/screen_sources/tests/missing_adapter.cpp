// TEST-FIRST bridge only. No production library or power-rule implementation.
// The future bridge replays the JSON history against the internal versioned API
// and returns the final operation's result. This stub reports absence explicitly.
#include <chipcae/geometry/ecad/ipc2581.hpp>
#include <iostream>
#include <string>
#include <type_traits>

int main() {
    using chipcae::geometry::ecad::Component;
    static_assert(std::is_same_v<decltype(Component::id), std::string>);
    static_assert(std::is_same_v<decltype(Component::package), std::string>);
    std::string request;
    std::getline(std::cin, request);
    if (request.empty()) {
        return 2;
    }
    std::cout
        << R"({"ok":false,"errors":[{"code":"NOT_IMPLEMENTED","reason":"screen_sources adapter is absent; TEST-FIRST stub","affected_object":"screen_sources","field":"/","next_action":"implement versioned adapter","scope":"adapter-selftest"}]})"
        << '\n';
}
