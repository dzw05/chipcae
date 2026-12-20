// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "rational.hpp"
#include "screen_mapping_gate/checker.hpp"

#include <optional>
#include <stdexcept>
namespace screen_mapping_gate::detail {
struct Area {
    Q planar;
    double annular{};
    bool known{true}, diagonal{};
};
void validate_polygon(const Polygon&);
Area area(const LayoutV1&,
          std::size_t layer,
          std::int64_t x0,
          std::int64_t x1,
          std::int64_t y0,
          std::int64_t y1);
std::optional<bool> spanning(const LayoutV1&, const Bridge&);
std::optional<bool> contact(const LayoutV1&, const Via&, const std::string& layer);
} // namespace screen_mapping_gate::detail
