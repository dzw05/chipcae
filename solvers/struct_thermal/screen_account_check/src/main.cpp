#include <iostream>

// Test-first placeholder for the leaf-private file-in / JSON-report-out protocol.
// argv[1] will name a versioned synthetic fixture. No solver is called.
int main(int, char**) {
    std::cout
        << R"({"implementation":[],"engineering":[],"eligible":false,"retain_baseline":true,"solver_calls":0,"missing_reason":"offline account checker not implemented"})"
        << '\n';
    return 0;
}
