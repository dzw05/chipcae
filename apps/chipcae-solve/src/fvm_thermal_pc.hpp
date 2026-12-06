#pragma once

#include <string>

namespace chipcae::solve::detail {
struct FvmThermalPc {
    std::string pc;
    bool fallback;
};

inline FvmThermalPc fvm_thermal_pc_for(const std::string& case_pc, bool have_hypre) {
    if (case_pc == "gamg")
        return {have_hypre ? "hypre" : "gamg", !have_hypre};
    return {case_pc, false};
}
} // namespace chipcae::solve::detail
