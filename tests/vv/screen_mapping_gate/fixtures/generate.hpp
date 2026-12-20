// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "screen_mapping_gate/checker.hpp"

#include <functional>

namespace mapping_fixtures {
using namespace screen_mapping_gate;
struct Expected {
    std::string check_id, object_id;
    Status status;
    std::string unit;
    bool reason_required{};
};
struct Vector {
    std::string name;
    LayoutV1 layout;
    MappingObservationV1 observation;
    std::vector<Expected> expected;
};
Polygon rectangle(std::string id,
                  std::string layer,
                  std::int64_t x0,
                  std::int64_t y0,
                  std::int64_t x1,
                  std::int64_t y1);
Vector half(std::string name);
std::vector<Vector> positive_vectors();
std::vector<Vector> mutations();
Vector million_cells();
} // namespace mapping_fixtures
