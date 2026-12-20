// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "screen_mapping_gate/types.hpp"

namespace screen_mapping_gate {
// Internal versioned API only. Tests supply independently derived expectations.
Report check_mapping(const LayoutV1&, const MappingObservationV1&);
Status check_relative_error(double signed_relative_error);
std::size_t cell_index(
    std::size_t i, std::size_t j, std::size_t k, std::size_t nx, std::size_t ny, std::size_t nz);
std::string serialize_report(const Report&);
Report deserialize_report(const std::string&);
} // namespace screen_mapping_gate
