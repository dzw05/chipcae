#pragma once

#include "chipcae/mesh/background/tensor_grid.hpp"

#include <array>
#include <functional>
#include <vector>

namespace chipcae::mesh {
struct ThicknessLevelPlan {
    Local levels = 1;                     // 钉住的面内层级数（GridReport::levels 同义）
    std::array<std::vector<Local>, 3> kz; // [0]=P/2, [1]=P, [2]=2P，每层一个值
    std::array<Index, 3> cell_budget{};   // [0]=ceil(B/2), [1]=B, [2]=2B
    bool grading_unity = true;            // 所有层 grading == 1（精确相等）
    Local first_nonunit_grading_layer = -1;
};
struct ThicknessLevelReport {
    int level =
        0; // 固定三值编号 0/1/2 = P/2、P、2P（用 int 只是三值枚举，不是计数）；编号不随运行顺序变
    Real scale = 1; // 0.5、1、2
    std::vector<Local> kz;
    Index cells = 0, dense_cells = 0, void_cells = 0, cell_budget = 0;
    std::array<Real, 2> h_xy_min{}, h_xy_max{}; // x、y 轴的最小、最大单元宽
    std::vector<Real> h_z_min, h_z_max;         // 每层 z 向最小、最大单元高
    Real background_volume = 0;                 // 保留单元的 Σ dx·dy·dz，未切割，单位 m³
    Local grid_levels =
        1; // 该档实际使用的面内层级数（等于 grid_report.levels，应与 plan.levels 相同）
};
struct ThicknessSequenceReport {
    ThicknessLevelPlan plan;
    std::array<ThicknessLevelReport, 3> levels;
    Index total_cells = 0; // 三档 cells 之和
    Real cost_ratio = 0;   // total_cells / levels[1].cells; zero when production has no cells
};
Expected<ThicknessLevelPlan>
plan_thickness_levels(const StackModel& production, const GridOptions&, Local kz_min);
using ThicknessLevelVisitor =
    std::function<Expected<bool>(const ThicknessLevelReport&, HexMeshArrays&)>;
Expected<ThicknessSequenceReport> for_each_thickness_level(const StackModel& production,
                                                           const GridOptions&,
                                                           Local kz_min,
                                                           const ThicknessLevelVisitor&);
Expected<ThicknessSequenceReport> for_each_thickness_level(const StackModel& production,
                                                           const GridOptions&,
                                                           Local kz_min,
                                                           const Polyset&,
                                                           const ThicknessLevelVisitor&);
} // namespace chipcae::mesh
