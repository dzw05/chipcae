#include "detail.hpp"

namespace chipcae::solvers::struct_thermal::screen_perdie::v1 {
namespace {
const detail::Die& find_die(const detail::Dies& dies, std::string_view id) {
    auto it = std::ranges::find_if(dies, [&](const auto& d) { return d.source->die == id; });
    if (it == dies.end())
        detail::invalid("/die_id", "die absent from supplied snapshot");
    return *it;
}
std::optional<bool>
crossing(FieldViewV1 a, FieldViewV1 b, const detail::Peak& old_peak, const detail::Peak& new_peak) {
    if (old_peak.tied || new_peak.tied)
        return {};
    const auto& x = old_peak.best->xyz_m;
    const auto& y = new_peak.best->xyz_m;
    const std::array before{a.x_m, a.y_m, a.z_m}, after{b.x_m, b.y_m, b.z_m};
    bool unresolved = false;
    for (Id d = 0; d < 3; ++d) {
        const auto [lo, hi] = std::minmax(x[d], y[d]);
        if (!(lo < hi))
            continue;
        // A face between both centroids exists on both meshes. A change in
        // index caused only by inserting a plane is insufficient evidence.
        auto face = std::upper_bound(before[d].begin(), before[d].end(), lo);
        for (; face != before[d].end() && *face < hi; ++face)
            if (std::ranges::binary_search(after[d], *face))
                return true;
        if (!std::ranges::equal(before[d], after[d]))
            unresolved = true;
    }
    if (unresolved)
        return {};
    return false;
}
} // namespace

std::optional<bool> refinement_temperature_risk(double delta_K) {
    if (!std::isfinite(delta_K))
        return {};
    return std::abs(delta_K) > 0.1;
}
Comparison diagnose_supplied_snapshots(FieldViewV1 a, FieldViewV1 b, std::string_view id) {
    Comparison result;
    auto error = detail::guarded([&] {
        if (a.method != b.method)
            detail::invalid("/method", "different discretizations");
        const auto before = detail::prepare(a), after = detail::prepare(b);
        const auto& old_die = find_die(before, id);
        const auto& new_die = find_die(after, id);
        const auto& old = *old_die.peak.best;
        const double previous = a.temperature[old.cv];
        Diagnostic d{};
        d.peak_delta_K = b.temperature[new_die.peak.best->cv] - previous;
        d.temperature_risk = refinement_temperature_risk(d.peak_delta_K).value();
        if (old_die.region->side == new_die.region->side &&
            old_die.region->material == new_die.region->material &&
            old_die.region->layer == new_die.region->layer) {
            auto parts = detail::locate(b, *new_die.region, old.xyz_m);
            if (!parts.empty())
                d.old_point_delta_K = b.temperature[b.parts[parts.front()].cv_id] - previous;
            d.position_risk = crossing(a, b, old_die.peak, new_die.peak);
        }
        if (!d.old_point_delta_K)
            d.missing =
                Error{"POINT_MISSING", "/old_point", "old peak lacks matching material support"};
        result.diagnostic = std::move(d);
    });
    if (error)
        result.error = std::move(*error);
    return result;
}
} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1
