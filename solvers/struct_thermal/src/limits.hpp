#pragma once
#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace chipcae::solvers::struct_thermal::detail {
inline constexpr std::size_t max_sources = 100000, max_blocks = 256;
// Leave signed-index headroom for ghosts, multigrid and reduction rounding.
inline constexpr std::size_t index_limit = std::numeric_limits<int>::max() / 4;
inline std::size_t slots(std::size_t limit, unsigned ratio) {
    return std::uint64_t(std::max(default_max_cells, limit)) * ratio / 5;
}

// All products are bounded before narrowing to the device's signed indices.
inline bool dimensions(std::size_t nx,
                       std::size_t ny,
                       std::size_t nz,
                       std::size_t max_cells,
                       std::size_t bx = 1,
                       std::size_t by = 1) {
    if (max_cells > index_limit || !nx || !ny || !nz || nx > max_cells / ny ||
        nx * ny > max_cells / nz || !bx || !by || bx > nx || by > ny || bx > max_blocks / by)
        return false;
    return nx + 2 * bx <= slots(max_cells, 8) / (ny + 2 * by) / (nz + 2);
}

inline bool matches_cell_count(std::size_t nx, std::size_t ny, std::size_t nz, std::size_t count) {
    // No caller-specific cell budget here. Guard the product with the solver's index ceiling.
    return dimensions(nx, ny, nz, index_limit) && nx * ny * nz == count;
}

inline bool valid_axis(const Field& v) {
    if (v.size() < 2 || !std::isfinite(v.back() - v.front()))
        return false;
    for (std::size_t i = 1; i < v.size(); ++i)
        if (!(v[i] > v[i - 1]))
            return false;
    return true;
}

// Same coarsening plan for the allocation preflight and actual hierarchy.
struct Coarsening {
    double logRatio = 0;
    explicit Coarsening(const Problem& p) {
        for (const auto& m : p.materials)
            if (m.tensor == Tensor::diag3) {
                double r = std::log2(m.k[0]) - std::log2(m.k[1]);
                if (std::abs(r) > std::abs(logRatio))
                    logRatio = r;
            }
        auto width = [](const Field& v) {
            return std::log2(v.back() - v.front()) - std::log2(v.size() - 1);
        };
        logRatio += 2 * (width(p.y) - width(p.x));
    }
    std::array<int, 2> next(int nx, int ny) {
        int sx = nx > 1 ? 2 : 1, sy = ny > 1 ? 2 : 1;
        if (nx > 1 && ny > 1) {
            if (logRatio > 2)
                sy = 1;
            else if (logRatio < -2)
                sx = 1;
        }
        logRatio += 2 * (sy - sx);
        return {sx, sy};
    }
};
inline bool fits_levels(const Problem& p, const Options& o) {
    Coarsening plan(p);
    int nx = int(p.x.size() - 1), ny = int(p.y.size() - 1);
    std::size_t remaining = slots(o.max_cells, 18);
    for (;;) {
        // Empty coarse blocks still have two ghost columns on each axis.
        auto slots = (p.z.size() + 1) * (nx + 2 * o.blocks[0]) * (ny + 2 * o.blocks[1]);
        if (slots > remaining)
            return false;
        remaining -= slots;
        if (nx == 1 && ny == 1)
            return true;
        auto [sx, sy] = plan.next(nx, ny);
        nx = (nx + sx - 1) / sx;
        ny = (ny + sy - 1) / sy;
    }
}
} // namespace chipcae::solvers::struct_thermal::detail
