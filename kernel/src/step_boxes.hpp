#pragma once
#include "import_common.hpp"

namespace chipcae::importer {
// Diagnostic measurement mode. Does not produce a thermal stack or repair topology.
int run_step_boxes(const ImportOptions&, const std::string& scales);
} // namespace chipcae::importer
