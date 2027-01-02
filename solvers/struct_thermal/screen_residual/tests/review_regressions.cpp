#include "../fixtures/synthetic.hpp"

#include <cmath>
#include <iostream>
using namespace chipcae::struct_thermal::screen_residual;
int main() {
    unsigned failures = 0;
    auto in = fixtures::cube();
    in.boundaries = {{0, 4, 0x1.0000000000001p-1022, 0}};
    in.x = {0x1.0000000000001p0};
    in.rhs = {0x1.0000000000002p-1022};
    in.rtol = 1e-40;
    failures += evaluate_residual(in).status != Status::rejected;
    in = fixtures::cube();
    in.conductivity[2][0] = 0x1p53;
    in.x = in.source = {0x1p54};
    in.bottom_temperature = 0x1p54;
    in.ambient_temperature = 0;
    in.top_film_resistance = 1;
    const auto balance = evaluate_balance(in);
    failures += balance.status != Status::fail || std::abs(balance.global_balance + 1) > 1e-15;
    in = fixtures::cube();
    in.boundaries.insert(in.boundaries.begin(), {{0, 0, 1, 0}, {0, 1, 1, 2}});
    in.rhs = {6};
    failures += evaluate_residual(in).status != Status::rejected;
    failures += evaluate_balance(in).status != Status::rejected;
    std::cout << "review regressions: failures=" << failures << " skips=0\n";
    return failures ? 1 : 0;
}
