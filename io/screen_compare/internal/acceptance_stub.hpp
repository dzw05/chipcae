#pragma once

#include <string>
#include <string_view>

namespace chipcae::screen_compare::internal {
// Temporary RED-phase link seam. Replace with a thin adapter to the real private
// library, never with test-specific answers. No parsing, solving or publication.
inline std::string acceptance_request(std::string_view /*request*/) {
    return "null";
}
} // namespace chipcae::screen_compare::internal
