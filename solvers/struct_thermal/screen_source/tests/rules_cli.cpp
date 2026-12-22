#include "power_rules.hpp"

#include <iostream>
#include <iterator>
int main() {
    const std::string request{std::istreambuf_iterator<char>(std::cin), {}};
    std::cout << chipcae::screen::power_rules_v1(request);
}
