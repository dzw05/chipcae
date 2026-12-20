#include <iostream>
#include <iterator>
#include <string>

// Test-only transport seam, not a production implementation or public interface.
// Replace this body with calls to the versioned leaf implementation in the GREEN pass.
int main() {
    const std::string request{std::istreambuf_iterator<char>{std::cin},
                              std::istreambuf_iterator<char>{}};
    if (request.empty()) {
        return 2;
    }
    std::cout << R"({"error":"NOT_IMPLEMENTED","reason":"screen audit leaf is absent"})" << '\n';
    return 0;
}
