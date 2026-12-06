#pragma once

#include "chipcae/solve/case_loader.hpp"

namespace chipcae::solve {
// Test-first linkable stub. No production caller uses this yet; acceptance
// assertions exercise the missing lookup without failing to compile.
inline double
product_copper_fraction(const mesh::HexMeshArrays&, std::size_t, Index, std::size_t, std::size_t) {
    return 0;
}
} // namespace chipcae::solve
