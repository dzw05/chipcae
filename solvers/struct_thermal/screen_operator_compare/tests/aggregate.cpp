#include "check.hpp"

#include <iomanip>

int main() {
    using namespace acceptance;
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);
    Suite suite;
    for (auto tests : {scenarios_test, oracle_test, validation}) {
        const auto before = suite.runs;
        tests(suite);
        if (suite.runs == before) {
            std::cerr << "FAIL empty test group\n";
            return 1;
        }
    }
    std::cout << "Synthetic screen_ls_operators: " << suite.runs << " cases, " << suite.failures
              << " failed\n";
    return suite.failures == 0 ? 0 : 1;
}
