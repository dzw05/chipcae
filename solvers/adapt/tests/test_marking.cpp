#include "common.hpp"

#include <array>
int main() {
    const std::array<double, 3> indicators{4.0, 9.0, 0.0};
    const auto marked = chipcae::adapt::doerfler(indicators, test::kDoerflerTheta);
    if (!marked || *marked.value != std::vector<std::size_t>{1, 0}) {
        std::cerr << "Dorfler must cover the prescribed fraction of squared error\n";
        return 1;
    }
}
