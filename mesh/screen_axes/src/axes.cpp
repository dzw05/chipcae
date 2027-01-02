#include "detail.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <set>

namespace chipcae::mesh::screen_axes::v1 {
namespace detail {
namespace {
using Planes = std::set<double>;

Result<std::uint64_t>
intervals(const Planes& planes, std::span<const double> seed, const char* field) {
    double previous = -1;
    for (double x : seed) {
        if (!std::isfinite(x) || x < 0 || x > *planes.rbegin() || x <= previous)
            return invalid(field);
        previous = x;
    }
    // Count only missing mandatory coordinates. In particular, don't copy a
    // long seed before checking the reservation for the augmented product.
    std::uint64_t count = planes.size() - 1;
    std::size_t shared = 0;
    for (double x : planes)
        if (std::binary_search(seed.begin(), seed.end(), x))
            ++shared;
    return count + (seed.size() - shared);
}

double merge_axis(const Planes& planes,
                  std::span<const double> seed,
                  std::size_t n,
                  std::vector<double>& axis) {
    axis.reserve(n + 1);
    std::set_union(
        planes.begin(), planes.end(), seed.begin(), seed.end(), std::back_inserter(axis));
    double minimum = std::numeric_limits<double>::infinity();
    for (std::size_t i = 1; i < axis.size(); ++i)
        minimum = std::min(minimum, axis[i] - axis[i - 1]);
    return minimum;
}
} // namespace

Result<MeshPlan> make_axes(const Stack& stack,
                           const AxisSeed& seed,
                           const std::array<double, 2>& footprint,
                           Limits limits) {
    Planes x{0, metres(footprint[0])}, y{0, metres(footprint[1])}, z{0};
    for (const auto& slice : stack.layers) {
        z.insert(slice.top_m);
        for (const auto& s : slice.sources) {
            const auto& r = s.rect;
            x.insert({metres(r[0]), metres(r[2])});
            y.insert({metres(r[1]), metres(r[3])});
        }
    }
    auto nx = intervals(x, seed.x_m, "/axes_m/x");
    auto ny = intervals(y, seed.y_m, "/axes_m/y");
    auto nz = intervals(z, seed.z_m, "/axes_m/z");
    for (auto* n : {&nx, &ny, &nz})
        if (auto* error = std::get_if<Error>(n))
            return *error;

    MeshPlan p;
    p.shape = {std::get<0>(nx), std::get<0>(ny), std::get<0>(nz)};
    auto cells = checked_cells(p.shape, limits);
    if (auto* error = std::get_if<Error>(&cells))
        return *error;
    // Each nonempty block, region and used material owns at least one
    // cell. C+1 bounds every axis length and every output column.
    constexpr auto stride =
        std::max({sizeof(double), sizeof(Id), sizeof(Bounds), sizeof(Region), sizeof(Tensor)});
    auto bytes = checked_bytes(static_cast<std::uint64_t>(std::get<Id>(cells)) + 1, stride);
    if (auto* error = std::get_if<Error>(&bytes))
        return *error;

    const double dx = merge_axis(x, seed.x_m, p.shape[0], p.axes.x_m);
    const double dy = merge_axis(y, seed.y_m, p.shape[1], p.axes.y_m);
    const double dz = merge_axis(z, seed.z_m, p.shape[2], p.axes.z_m);
    // All widths are bounded above by the validated footprint/stack (<1 m).
    // The Cartesian product actually contains the three minimum widths.
    const double volume = dx * dy * dz;
    if (!(dx > 0 && dy > 0 && dz > 0 && volume > 0 && std::isfinite(volume)))
        return invalid("/axes_m");
    return p;
}
} // namespace detail

Result<MeshPlan> plan_mesh(const MeshInput& input, const AxisSeed& seed, Limits limits) {
    auto validated = detail::validate(input);
    if (auto* error = std::get_if<Error>(&validated))
        return *error;
    auto& stack = std::get<detail::Stack>(validated);
    auto result = detail::make_axes(stack, seed, input.footprint_um, limits);
    if (auto* p = std::get_if<MeshPlan>(&result)) {
        detail::build_blocks(input, stack, *p);
        p->material_evidence = input.material_evidence;
    }
    return result;
}
} // namespace chipcae::mesh::screen_axes::v1
