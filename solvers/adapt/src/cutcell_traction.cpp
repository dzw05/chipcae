#include "chipcae/adapt/cutcell/traction.hpp"

#include <algorithm>

namespace chipcae::adapt::cutcell {
namespace {
using Polygon = std::vector<Vec3>;
Polygon clip(const Polygon& p, std::size_t axis, double bound, double sign) {
    Polygon out;
    if (p.empty())
        return out;
    auto a = p.back();
    double da = sign * (a[axis] - bound);
    for (const auto& b : p) {
        const double db = sign * (b[axis] - bound);
        if ((da <= 0) != (db <= 0))
            out.push_back(a + (b - a) * (da / (da - db)));
        if (db <= 0)
            out.push_back(b);
        a = b;
        da = db;
    }
    return out;
}
Polygon rectangle(Polygon p, double x0, double x1, double y0, double y1) {
    return clip(clip(clip(clip(p, 0, x0, -1), 0, x1, 1), 1, y0, -1), 1, y1, 1);
}
double area(const Polygon& p) {
    if (p.empty())
        return 0;
    Vec3 sum{};
    for (std::size_t i = 0; i < p.size(); ++i)
        sum = sum + cross(p[i] - p[0], p[(i + 1) % p.size()] - p[0]);
    return .5 * norm(sum);
}
double cross2(const Vec3& a, const Vec3& b) {
    return a[0] * b[1] - a[1] * b[0];
}
// Green's theorem: split each polygon edge at its circle intersections.
// Inside intervals contribute triangle area, outside intervals circular sectors.
double disk_area(const Polygon& p, const Vec3& center, double radius) {
    double sum = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        auto a = p[i] - center, b = p[(i + 1) % p.size()] - center;
        a[2] = b[2] = 0;
        const auto d = b - a;
        const double dd = dot(d, d);
        if (!(dd > 0))
            continue;
        std::vector<double> cuts{0, 1};
        const double ad = dot(a, d), disc = ad * ad - dd * (dot(a, a) - radius * radius);
        if (disc > 0)
            for (double t : {(-ad - std::sqrt(disc)) / dd, (-ad + std::sqrt(disc)) / dd})
                if (t > 0 && t < 1)
                    cuts.push_back(t);
        std::sort(cuts.begin(), cuts.end());
        for (std::size_t j = 1; j < cuts.size(); ++j) {
            const auto x = a + d * cuts[j - 1], y = a + d * cuts[j];
            const auto midpoint = (x + y) * .5;
            sum += dot(midpoint, midpoint) <= radius * radius
                       ? .5 * cross2(x, y)
                       : .5 * radius * radius * std::atan2(cross2(x, y), dot(x, y));
        }
    }
    return std::abs(sum);
}
} // namespace
Result<double>
restricted_interface_area(const Mesh& m, const Face& f, const TractionRestriction& r) {
    const double radius = .25 * (r.top - r.bottom);
    if (!(radius > 0) || !std::isfinite(radius) || !(r.half_u > radius) || !(r.half_v > radius) ||
        std::abs(norm(r.u) - 1) > 1e-12 || std::abs(norm(r.v) - 1) > 1e-12 ||
        std::abs(dot(r.u, r.v)) > 1e-12 || std::abs(r.u[2]) > 1e-12 || std::abs(r.v[2]) > 1e-12)
        return {std::nullopt, "invalid rectangular die traction restriction"};
    Polygon p;
    for (auto id : f.vertices) {
        const auto x = m.vertices[id] - r.center;
        p.push_back({dot(x, r.u), dot(x, r.v), m.vertices[id][2]});
    }
    bool die = false;
    for (auto e : f.owners)
        die = die || m.cells[e].material == r.die_material;
    if (die) {
        // On a prism surface, distance to the nearest edge is the minimum
        // in-face distance to its four boundary lines. Corner balls are included.
        const Vec3 normal{dot(f.normal, r.u), dot(f.normal, r.v), f.normal[2]};
        std::size_t axis = 0;
        for (std::size_t d = 1; d < 3; ++d)
            if (std::abs(normal[d]) > std::abs(normal[axis]))
                axis = d;
        if (std::abs(std::abs(normal[axis]) - 1) > 1e-10)
            return {std::nullopt, "die interface is not on a rectangular prism surface"};
        const Vec3 lower{-r.half_u, -r.half_v, r.bottom}, upper{r.half_u, r.half_v, r.top};
        for (std::size_t d = 0; d < 3; ++d)
            if (d != axis)
                p = clip(clip(p, d, lower[d] + radius, -1), d, upper[d] - radius, 1);
        return {area(p), {}};
    }
    // Outside the die footprint on its bottom/top layer plane, the excluded
    // set is the rounded rectangle (footprint Minkowski-summed with a disk).
    // Split it into disjoint rectangles and quarter disks; integrate analytically.
    const double z = p.empty() ? r.bottom : p.front()[2];
    if (std::abs(std::abs(f.normal[2]) - 1) > 1e-10 ||
        std::min(std::abs(z - r.bottom), std::abs(z - r.top)) > 1e-10 * (r.top - r.bottom))
        return {std::nullopt, "package layer interface not on a die outline plane"};
    double removed = area(rectangle(p, -r.half_u, r.half_u, -r.half_v - radius, r.half_v + radius));
    for (double sign : {-1., 1.}) {
        const double a = sign * r.half_u, b = sign * (r.half_u + radius);
        removed += area(rectangle(p, std::min(a, b), std::max(a, b), -r.half_v, r.half_v));
    }
    for (double sx : {-1., 1.})
        for (double sy : {-1., 1.}) {
            auto corner = clip(clip(p, 0, sx * r.half_u, -sx), 1, sy * r.half_v, -sy);
            removed += disk_area(corner, {sx * r.half_u, sy * r.half_v, z}, radius);
        }
    return {std::clamp(f.area - removed, 0., f.area), {}};
}

namespace {
double polygon_integral(const Polygon& p, const std::function<double(const Vec3&)>& f) {
    if (p.empty())
        return 0;
    long double sum = 0;
    for (std::size_t j = 1; j + 1 < p.size(); ++j) {
        const auto& a = p[0];
        const auto& b = p[j];
        const auto& c = p[j + 1];
        const double measure = .5 * norm(cross(b - a, c - a));
        sum += measure / 3 *
               (f(a * (2. / 3) + b / 6 + c / 6) + f(a / 6 + b * (2. / 3) + c / 6) +
                f(a / 6 + b / 6 + c * (2. / 3)));
    }
    return static_cast<double>(sum);
}
double arc_primitive(unsigned a, unsigned b, double theta) {
    const double s = std::sin(theta), c = std::cos(theta);
    if (a == 0 && b == 0)
        return theta / 2 + std::sin(2 * theta) / 4;
    if (a == 1 && b == 0)
        return s - s * s * s / 3;
    if (a == 0 && b == 1)
        return -c * c * c / 3;
    if (a == 2 && b == 0)
        return 3 * theta / 8 + std::sin(2 * theta) / 4 + std::sin(4 * theta) / 32;
    if (a == 1 && b == 1)
        return -c * c * c * c / 4;
    return theta / 8 - std::sin(4 * theta) / 32;
}
// Green's theorem Q=x^(a+1)y^b/(a+1), integrated over straight segments
// and circle arcs. These six moments integrate any quadratic exactly.
std::array<double, 6> disk_moments(const Polygon& polygon, const Vec3& center, double radius) {
    constexpr std::array<std::array<unsigned, 2>, 6> powers{
        {{0, 0}, {1, 0}, {0, 1}, {2, 0}, {1, 1}, {0, 2}}};
    std::array<double, 6> sums{};
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        auto a = polygon[i] - center, b = polygon[(i + 1) % polygon.size()] - center;
        a[2] = b[2] = 0;
        const auto d = b - a;
        const double dd = dot(d, d), ad = dot(a, d),
                     disc = ad * ad - dd * (dot(a, a) - radius * radius);
        if (!(dd > 0))
            continue;
        std::vector<double> cuts{0, 1};
        if (disc > 0)
            for (double t : {(-ad - std::sqrt(disc)) / dd, (-ad + std::sqrt(disc)) / dd})
                if (t > 0 && t < 1)
                    cuts.push_back(t);
        std::sort(cuts.begin(), cuts.end());
        for (std::size_t k = 1; k < cuts.size(); ++k) {
            const auto x = a + d * cuts[k - 1], y = a + d * cuts[k];
            const bool inside = dot((x + y) * .5, (x + y) * .5) <= radius * radius;
            const double angle = std::atan2(cross2(x, y), dot(x, y)),
                         theta = std::atan2(x[1], x[0]);
            for (std::size_t j = 0; j < powers.size(); ++j) {
                const auto px = powers[j][0], py = powers[j][1];
                double integral = 0;
                if (inside) {
                    for (double t : {.5 - .5 / std::sqrt(3.), .5 + .5 / std::sqrt(3.)}) {
                        const auto point = x * (1 - t) + y * t;
                        integral += .5 * (y[1] - x[1]) * std::pow(point[0], px + 1) *
                                    std::pow(point[1], py) / (px + 1);
                    }
                } else {
                    integral =
                        std::pow(radius, px + py + 2) / (px + 1) *
                        (arc_primitive(px, py, theta + angle) - arc_primitive(px, py, theta));
                }
                sums[j] += integral;
            }
        }
    }
    if (sums[0] < 0)
        for (auto& x : sums)
            x = -x;
    return sums;
}
} // namespace
Result<double> restricted_interface_integral(const Mesh& m,
                                             const Face& f,
                                             const TractionRestriction& r,
                                             const std::function<double(const Vec3&)>& integrand) {
    const auto valid = restricted_interface_area(m, f, r);
    if (!valid)
        return {std::nullopt, valid.error};
    const double radius = .25 * (r.top - r.bottom);
    Polygon p;
    for (auto id : f.vertices) {
        const auto x = m.vertices[id] - r.center;
        p.push_back({dot(x, r.u), dot(x, r.v), m.vertices[id][2]});
    }
    const auto world = [&](const Vec3& x) {
        return Vec3{r.center[0], r.center[1], 0} + r.u * x[0] + r.v * x[1] + Vec3{0, 0, x[2]};
    };
    const auto fun = [&](const Vec3& x) { return integrand(world(x)); };
    bool die = false;
    for (auto e : f.owners)
        die = die || m.cells[e].material == r.die_material;
    if (die) {
        const Vec3 normal{dot(f.normal, r.u), dot(f.normal, r.v), f.normal[2]};
        std::size_t axis = 0;
        for (std::size_t d = 1; d < 3; ++d)
            if (std::abs(normal[d]) > std::abs(normal[axis]))
                axis = d;
        const Vec3 lower{-r.half_u, -r.half_v, r.bottom}, upper{r.half_u, r.half_v, r.top};
        for (std::size_t d = 0; d < 3; ++d)
            if (d != axis)
                p = clip(clip(p, d, lower[d] + radius, -1), d, upper[d] - radius, 1);
        return {polygon_integral(p, fun), {}};
    }
    double removed = polygon_integral(
        rectangle(p, -r.half_u, r.half_u, -r.half_v - radius, r.half_v + radius), fun);
    for (double sign : {-1., 1.}) {
        const double a = sign * r.half_u, b = sign * (r.half_u + radius);
        removed += polygon_integral(
            rectangle(p, std::min(a, b), std::max(a, b), -r.half_v, r.half_v), fun);
    }
    const double z = p.empty() ? r.bottom : p.front()[2];
    for (double sx : {-1., 1.})
        for (double sy : {-1., 1.}) {
            const auto corner = clip(clip(p, 0, sx * r.half_u, -sx), 1, sy * r.half_v, -sy);
            const Vec3 center{sx * r.half_u, sy * r.half_v, z};
            const auto moments = disk_moments(corner, center, radius);
            const double h = radius;
            const double v0 = fun(center), xp = fun(center + Vec3{h, 0, 0}),
                         xm = fun(center - Vec3{h, 0, 0}), yp = fun(center + Vec3{0, h, 0}),
                         ym = fun(center - Vec3{0, h, 0});
            const double ax = (xp - xm) / (2 * h), ay = (yp - ym) / (2 * h),
                         axx = (xp + xm - 2 * v0) / (2 * h * h),
                         ayy = (yp + ym - 2 * v0) / (2 * h * h),
                         axy = (fun(center + Vec3{h, h, 0}) - xp - yp + v0) / (h * h);
            removed += v0 * moments[0] + ax * moments[1] + ay * moments[2] + axx * moments[3] +
                       axy * moments[4] + ayy * moments[5];
        }
    return {polygon_integral(p, fun) - removed, {}};
}
} // namespace chipcae::adapt::cutcell
