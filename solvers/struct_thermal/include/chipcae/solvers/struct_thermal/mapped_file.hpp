#pragma once
#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <filesystem>

namespace chipcae::solvers::struct_thermal {
// Geometry/material exchange only. Conditions must be supplied explicitly by the consumer.
// Native CV order is (i*ny+j)*nz+k. Readers reject unknown versions and trailing data.
mesh::Expected<bool> write_mapped_file(const std::filesystem::path&, const Problem&);
mesh::Expected<Problem> read_mapped_file(const std::filesystem::path&,
                                         std::size_t max_cells = default_max_cells);
} // namespace chipcae::solvers::struct_thermal
