// Test-first compile stub. Replace with a binding to the production leaf, not a model
// of its expected behavior. No screen/1 operation is implemented here.
#include <iostream>
#include <string>

int main() {
    std::string request;
    while (std::getline(std::cin, request)) {
        std::cout << R"({"unimplemented":"screen ledger production binding"})" << '\n'
                  << std::flush;
    }
    return std::cin.bad() ? 1 : 0;
}
