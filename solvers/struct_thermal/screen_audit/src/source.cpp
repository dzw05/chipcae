#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
Error source_intersections(std::array<std::span<const double>, 3> axes,
                           std::span<const SourceBoxV1> sources,
                           std::span<const SourceInjectionV1> injections,
                           const std::function<Error(const SourceIntersectionV1&)>& sink) {
    std::array<std::size_t, 3> n{};
    for (std::size_t a = 0; a < 3; ++a) {
        if (axes[a].size() < 2)
            return {"source", "axis shape"};
        n[a] = axes[a].size() - 1;
        for (std::size_t i = 0; i < axes[a].size(); ++i)
            if (!std::isfinite(axes[a][i]) || (i && axes[a][i] <= axes[a][i - 1]))
                return {"source", "axis value"};
    }
    std::size_t count;
    if (auto e = checked_shape(n, count))
        return e;
    std::pair<std::size_t, std::size_t> previous{};
    for (std::size_t i = 0; i < injections.size(); ++i) {
        auto v = injections[i];
        auto key = std::pair{v.source, v.cv};
        if (v.source >= sources.size() || v.cv >= count || !std::isfinite(v.actual_W) ||
            (i && key <= previous))
            return {"source", "invalid or duplicate actual injection key"};
        previous = key;
    }
    std::size_t consumed = 0;
    for (std::size_t s = 0; s < sources.size(); ++s) {
        const auto& source = sources[s];
        if (!std::isfinite(source.density_W_m3))
            return {"source", "nonfinite source density"};
        for (std::size_t a = 0; a < 3; ++a)
            if (!std::isfinite(source.lo[a]) || !std::isfinite(source.hi[a]) ||
                source.lo[a] > source.hi[a])
                return {"source", "invalid source box"};
        // Reuses the prototype's independent intersection and separate geometry/load
        // moment construction; actual injection is supplied, never replaced by target.
        for (std::size_t j = 0; j < n[1]; ++j)
            for (std::size_t i = 0; i < n[0]; ++i)
                for (std::size_t k = 0; k < n[2]; ++k) {
                    SourceIntersectionV1 r{};
                    r.source = s;
                    r.cv = (j * n[0] + i) * n[2] + k;
                    double mantissa = 1;
                    int exponent = 0;
                    bool positive = true;
                    std::array<std::size_t, 3> p{i, j, k};
                    std::array<double, 3> center;
                    for (std::size_t a = 0; a < 3; ++a) {
                        double low = std::max(axes[a][p[a]], source.lo[a]),
                               high = std::min(axes[a][p[a] + 1], source.hi[a]);
                        if (high <= low) {
                            positive = false;
                        } else {
                            const double width = high - low;
                            if (!std::isfinite(width))
                                return {"source", "unrepresentable overlap width"};
                            int e;
                            mantissa *= std::frexp(width, &e);
                            exponent += e;
                        }
                        r.centroid[a] = std::midpoint(low, high);
                        center[a] = std::midpoint(axes[a][p[a]], axes[a][p[a] + 1]);
                    }
                    if (!positive)
                        continue;
                    r.volume_m3 = std::scalbn(mantissa, exponent);
                    if (!(r.volume_m3 > 0) || !std::isfinite(r.volume_m3))
                        return {"source", "nonfinite derived volume"};
                    if (consumed >= injections.size() || injections[consumed].source != s ||
                        injections[consumed].cv != r.cv)
                        return {"source", "missing original injection for positive overlap"};
                    r.actual_W = injections[consumed++].actual_W;
                    r.geometry_W = source.density_W_m3 * r.volume_m3;
                    auto moments = source_moments(r.geometry_W, r.centroid, center);
                    r.geometry_moment = moments.geometry;
                    r.load_moment = source_moments(r.actual_W, r.centroid, center).load;
                    auto lost_product = [](double x, double y, double product) {
                        return x != 0 && y != 0 && product == 0;
                    };
                    bool underflow = lost_product(source.density_W_m3, r.volume_m3, r.geometry_W);
                    for (std::size_t a = 0; a < 3; ++a)
                        underflow =
                            underflow ||
                            lost_product(r.geometry_W, r.centroid[a], r.geometry_moment[a]) ||
                            lost_product(r.actual_W, center[a], r.load_moment[a]);
                    if (underflow || !std::isfinite(r.geometry_W) ||
                        !std::all_of(r.geometry_moment.begin(),
                                     r.geometry_moment.end(),
                                     [](double x) { return std::isfinite(x); }) ||
                        !std::all_of(r.load_moment.begin(), r.load_moment.end(), [](double x) {
                            return std::isfinite(x);
                        }))
                        return {"source", "nonfinite derived power or moment"};
                    if (auto e = sink(r))
                        return e;
                }
    }
    if (consumed != injections.size())
        return {"source", "actual injection has no geometric support"};
    return {};
}
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
