#pragma once
#include "screen_compare/compare_v1.hpp"

namespace chipcae::screen_compare::v1 {
std::string sha256(std::string_view);
RunPlanV1
synthetic_plan(std::string_view case_bytes, std::string_view cells, std::string_view scenario);
void save(const std::filesystem::path& directory,
          std::string_view case_bytes,
          const RunPlanV1&,
          const ComparisonReportV1&);
} // namespace chipcae::screen_compare::v1
