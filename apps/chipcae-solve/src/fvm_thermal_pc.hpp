#pragma once

#include <string>

namespace chipcae::solve::detail {
struct FvmThermalPc {
    std::string pc;
    bool fallback;
};

// TEST-FIRST stub: preserve the current case-PC passthrough until implementation.
// No production caller uses this header yet.
inline FvmThermalPc fvm_thermal_pc_for(const std::string& case_pc, bool /*have_hypre*/) {
    return {case_pc, false};
}
} // namespace chipcae::solve::detail
