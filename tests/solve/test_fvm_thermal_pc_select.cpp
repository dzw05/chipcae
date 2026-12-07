#include "fvm_thermal_pc.hpp"

#include <array>
#include <iostream>
#include <string>

int main() {
    struct Row {
        std::string case_pc;
        bool have_hypre;
        std::string thermal_pc;
        bool fallback;
    };
    const std::array<Row, 4> rows{{
        {"jacobi", true, "jacobi", false},
        {"jacobi", false, "jacobi", false},
        {"gamg", true, "hypre", false},
        {"gamg", false, "gamg", true},
    }};
    int failures = 0;
    for (const auto& row : rows) {
        const auto selected =
            chipcae::solve::detail::fvm_thermal_pc_for(row.case_pc, row.have_hypre);
        // Keep these checks active in Release builds, where assert is disabled.
        if (selected.pc != row.thermal_pc || selected.fallback != row.fallback) {
            std::cerr << "case_pc=" << row.case_pc << " have_hypre=" << row.have_hypre
                      << ": expected pc=" << row.thermal_pc << " fallback=" << row.fallback
                      << "; got pc=" << selected.pc << " fallback=" << selected.fallback << '\n';
            ++failures;
        }
    }
    return failures == 0 ? 0 : 1;
}
