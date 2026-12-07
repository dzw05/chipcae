#pragma once

#include "chipcae/solve/case_loader.hpp"

#include <algorithm>
#include <cmath>

namespace chipcae::solve {
// Stack-dependent dimensions and the complete fraction array are validated once
// by product::problem(). Only global parent GIDs select columns here.
inline double product_copper_fraction(const mesh::HexMeshArrays& arrays,
                                      std::size_t layer_index,
                                      Index gid,
                                      std::size_t nz,
                                      std::size_t columns) {
    if (nz == 0 || columns == 0)
        throw InputError(ErrorCode::INPUT_INVALID, "invalid copper map dimensions");
    if (gid < 0 || static_cast<std::size_t>(gid) / nz >= columns)
        throw InputError(ErrorCode::INPUT_INVALID, "invalid element gid for copper map");
    if (layer_index >= arrays.copper_layer_of_layer.size())
        throw InputError(ErrorCode::INPUT_INVALID, "invalid copper layer mapping");
    const auto copper = arrays.copper_layer_of_layer[layer_index];
    if (arrays.copper_phi.size() % columns != 0)
        throw InputError(ErrorCode::INPUT_INVALID, "invalid copper map dimensions");
    const auto copper_layers =
        arrays.copper_phi.empty()
            ? static_cast<std::size_t>(std::count_if(arrays.copper_layer_of_layer.begin(),
                                                     arrays.copper_layer_of_layer.end(),
                                                     [](auto index) { return index >= 0; }))
            : arrays.copper_phi.size() / columns;
    if (copper < -1 || (copper >= 0 && static_cast<std::size_t>(copper) >= copper_layers))
        throw InputError(ErrorCode::INPUT_INVALID, "invalid copper layer mapping");
    if (copper == -1 || arrays.copper_phi.empty())
        return 0;
    const double f = arrays.copper_phi[static_cast<std::size_t>(copper) * columns +
                                       static_cast<std::size_t>(gid) / nz];
    if (!std::isfinite(f) || f < 0 || f > 1)
        throw InputError(ErrorCode::INPUT_INVALID, "invalid copper fraction");
    return f;
}
} // namespace chipcae::solve
