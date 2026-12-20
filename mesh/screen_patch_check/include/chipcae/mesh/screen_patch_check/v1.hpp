#pragma once

#include <string>
#include <string_view>

namespace chipcae::mesh::screen_patch_check::v1 {
struct ValidationReport {
    bool valid;
    std::string reason;
};
ValidationReport validate_input(std::string_view text);
} // namespace chipcae::mesh::screen_patch_check::v1
