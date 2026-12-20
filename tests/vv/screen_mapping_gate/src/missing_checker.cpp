// SPDX-License-Identifier: Apache-2.0
#include "screen_mapping_gate/checker.hpp"

namespace screen_mapping_gate {
// TEST-FIRST link stubs: deliberately provide no checker decisions or algorithms.
Report check_mapping(const LayoutV1&, const MappingObservationV1&) {
    return {};
}
Status check_relative_error(double) {
    return Status::unverified;
}
std::size_t
cell_index(std::size_t, std::size_t, std::size_t, std::size_t, std::size_t, std::size_t) {
    return 0;
}
std::string serialize_report(const Report&) {
    return {};
}
Report deserialize_report(const std::string&) {
    return {};
}
} // namespace screen_mapping_gate
