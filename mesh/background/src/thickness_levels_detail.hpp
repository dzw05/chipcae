#pragma once

#include "chipcae/mesh/background/thickness_levels.hpp"

namespace chipcae::mesh::detail {
Expected<ThicknessLevelReport>
thickness_level_report(const StackModel&, const HexMeshArrays&, int, Index);
} // namespace chipcae::mesh::detail
