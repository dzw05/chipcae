// SPDX-License-Identifier: Apache-2.0
#include "screen_benchmark/types.hpp"

namespace screen_benchmark::v1 {
std::vector<long double> column_reference(const Case& c) {
    const long double dz = 1.L / c.shape[2];
    const long double k = c.conductivity[2];
    const long double down_r = (1.L - dz / 2) / k;
    const long double up_r = dz / (2 * k) + 1.L / c.top_h;
    const long double downward = c.top_power_W * up_r / (down_r + up_r);
    std::vector<long double> result(c.shape[2]);
    for (std::size_t z = 0; z < c.shape[2]; ++z)
        result[z] = downward * (static_cast<long double>(z) + .5L) * dz / k;
    return result;
}
} // namespace screen_benchmark::v1
