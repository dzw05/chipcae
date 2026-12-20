#include "../internal/acceptance_stub.hpp"

#include <iostream>
#include <iterator>
#include <string>

int main() {
    const std::string request{std::istreambuf_iterator<char>{std::cin},
                              std::istreambuf_iterator<char>{}};
    std::cout << chipcae::screen_compare::internal::acceptance_request(request) << '\n';
    return std::cout ? 0 : 1;
}
