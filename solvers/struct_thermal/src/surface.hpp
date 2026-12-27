#pragma once
#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <algorithm>
#include <cmath>

namespace chipcae::solvers::struct_thermal::detail {
inline mesh::Expected<Source> surface_volume(const Problem& p, const SurfaceSource& s) {
    if (!(s.watts > 0 && std::isfinite(s.watts)))
        return mesh::Error{"surface_source", "expected positive finite power"};
    if (!(s.lo[2] == s.hi[2]) || p.z.size() < 2)
        return mesh::Error{"surface_source", "horizontal grid face required"};
    auto face = std::lower_bound(p.z.begin(), p.z.end(), s.lo[2]);
    if (face == p.z.end() || face + 1 == p.z.end() || *face != s.lo[2])
        return mesh::Error{"surface_source", "plane must coincide with grid face"};
    Source volume{s.lo, s.hi, s.watts};
    volume.hi[2] = *(face + 1);
    return volume;
}
} // namespace chipcae::solvers::struct_thermal::detail
