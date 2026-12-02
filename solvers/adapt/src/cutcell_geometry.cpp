#include "chipcae/adapt/cutcell/geometry.hpp"

#include <algorithm>
#include <limits>

namespace chipcae::adapt::cutcell {
double volume(const Box& b) {
    return (b.upper[0] - b.lower[0]) * (b.upper[1] - b.lower[1]) * (b.upper[2] - b.lower[2]);
}
Result<bool> Geometry::validate() const {
    for (std::size_t d = 0; d < 3; ++d)
        if (!std::isfinite(domain.lower[d]) || !std::isfinite(domain.upper[d]) ||
            !(domain.upper[d] > domain.lower[d]))
            return {std::nullopt, "invalid cutcell domain"};
    if (!std::isfinite(volume(domain)) || regions.empty())
        return {std::nullopt, "empty regions or nonfinite domain volume"};
    for (const auto& r : regions) {
        if (r.material <= 0)
            return {std::nullopt, "material ids must be positive (zero denotes void)"};
        for (const auto& p : r.planes)
            if (!std::isfinite(norm(p.normal)) || !(norm(p.normal) > 0) || !std::isfinite(p.offset))
                return {std::nullopt, "invalid cutting plane"};
    }
    return {true, {}};
}
int Geometry::material_at(const Vec3& x) const {
    const double scale = norm(domain.upper - domain.lower);
    for (std::size_t d = 0; d < 3; ++d)
        if (!std::isfinite(x[d]) || x[d] < domain.lower[d] || x[d] > domain.upper[d])
            return 0;
    for (const auto& r : regions) {
        bool inside = true;
        for (const auto& p : r.planes)
            inside =
                inside && dot(p.normal, x) - p.offset <=
                              64 * std::numeric_limits<double>::epsilon() * scale * norm(p.normal);
        if (inside)
            return r.material;
    }
    return 0;
}
std::vector<HalfSpace> Geometry::cutting_planes() const {
    std::vector<HalfSpace> result;
    for (const auto& r : regions)
        for (auto p : r.planes) {
            const double n = norm(p.normal);
            p.normal = p.normal / n;
            p.offset /= n;
            for (double x : p.normal)
                if (std::abs(x) > 1e-15) {
                    if (x < 0) {
                        p.normal = -p.normal;
                        p.offset = -p.offset;
                    }
                    break;
                }
            result.push_back(p);
        }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.normal < b.normal || (a.normal == b.normal && a.offset < b.offset);
    });
    const double scale = norm(domain.upper - domain.lower);
    result.erase(std::unique(result.begin(),
                             result.end(),
                             [&](const auto& a, const auto& b) {
                                 return norm(a.normal - b.normal) < 1e-14 &&
                                        std::abs(a.offset - b.offset) < 1e-14 * scale;
                             }),
                 result.end());
    return result;
}
} // namespace chipcae::adapt::cutcell
