// SPDX-License-Identifier: Apache-2.0
#include "generate.hpp"

#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace mapping_fixtures {
Polygon rectangle(std::string id,
                  std::string layer,
                  std::int64_t x0,
                  std::int64_t y0,
                  std::int64_t x1,
                  std::int64_t y1) {
    return {std::move(id), std::move(layer), {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, {}};
}
Vector half(std::string name) {
    Vector v;
    v.name = std::move(name);
    v.layout.copper = {rectangle("strip", "L0", 0, 0, 4, 2)};
    v.observation.cells = {{8, {0.5, 0.5}, {2, 2, 2}}};
    v.observation.layer_copper_volumes = {8};
    v.expected = {{"cell_volume", "cell/0", Status::pass, "m^3"},
                  {"layer_volume", "L0", Status::pass, "m^3"},
                  {"fraction", "cell/0", Status::pass, "1"},
                  {"tensor", "cell/0", Status::pass, "W/(m*K)"}};
    return v;
}
Vector million_cells() {
    auto v = half("million_cells_resource");
    v.layout.dimensions = {100, 100, 100};
    v.layout.x.clear();
    v.layout.y.clear();
    v.layout.z.clear();
    for (std::int64_t i = 0; i <= 100; ++i) {
        v.layout.x.push_back(i);
        v.layout.y.push_back(i);
        v.layout.z.push_back(i);
    }
    v.layout.layers = {{"L0", 0, 100}};
    v.layout.copper = {rectangle("full", "L0", 0, 0, 100, 100)};
    v.observation.cells.assign(1'000'000, {1, {0, 1}, {4, 4, 4}});
    v.observation.layer_copper_volumes = {1'000'000};
    v.expected = {{"cell_volume", "cell/999999", Status::pass, "m^3"},
                  {"layer_volume", "L0", Status::pass, "m^3"}};
    return v;
}
} // namespace mapping_fixtures
