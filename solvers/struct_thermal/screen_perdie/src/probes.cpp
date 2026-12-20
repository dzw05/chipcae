#include "detail.hpp"

#include <map>
#include <set>

namespace chipcae::solvers::struct_thermal::screen_perdie::v1 {
namespace detail {
namespace {
void check_key(const Key& key) {
    if (!identifier(key.result) || !identifier(key.die) || !identifier(key.side) ||
        (key.frame != "design" && key.frame != "material") || key.read_method != "cv-cell/1" ||
        !finite(key.xyz_um))
        invalid("/probes/key", "missing identity, invalid coordinates, frame or read method");
}
Probes requests_by_key(std::span<const Request> requests) {
    std::map<Key, std::set<std::string>> keys;
    for (const auto& r : requests) {
        check_key(r.key);
        if (!identifier(r.origin))
            invalid("/probes/origins", "invalid origin");
        keys[r.key].insert(r.origin);
    }
    Probes result;
    for (const auto& [key, origins] : keys) {
        Probe p{};
        p.key = key;
        p.origins.assign(origins.begin(), origins.end());
        p.missing = Error{
            "POINT_MISSING", "/probes/" + std::to_string(result.size()), "no matching support"};
        result.push_back(std::move(p));
    }
    return result;
}
} // namespace
std::vector<Id> locate(const Field& f, const Region& region, const XYZ& xyz_m) {
    std::vector<Id> parts;
    for (Id e : region.parts)
        if (contains(f.parts[e], xyz_m))
            parts.push_back(e);
    // Checked part row order is precisely (elem_gid, subcell).
    std::ranges::sort(parts);
    return parts;
}

Probes read_points(const Field& f,
                   const Dies& dies,
                   std::span<const Request> requests,
                   std::span<const CorrespondenceV1> mappings) {
    std::map<Key, const CorrespondenceV1*> by_key;
    for (const auto& m : mappings) {
        check_key(m.material_key);
        if (m.material_key.frame != "material" || !identifier(m.version) ||
            !identifier(m.target_side) || !finite(m.design_xyz_um) ||
            !by_key.emplace(m.material_key, &m).second)
            invalid("/correspondence", "duplicate, invalid or unversioned material mapping");
    }
    auto probes = requests_by_key(requests);
    for (auto& p : probes) {
        auto xyz = p.key.xyz_um;
        std::string_view side = p.key.side;
        if (p.key.frame == "material") {
            auto it = by_key.find(p.key);
            if (it == by_key.end()) {
                p.missing->reason = "no material correspondence";
                continue;
            }
            xyz = it->second->design_xyz_um;
            side = it->second->target_side;
        }
        auto die =
            std::ranges::find_if(dies, [&](const auto& d) { return d.source->die == p.key.die; });
        if (die == dies.end() || die->region->side != side)
            continue;
        p.parts = locate(f, *die->region, scale(xyz, 1e-6));
        if (p.parts.empty())
            continue;
        p.cv = f.parts[p.parts.front()].cv_id;
        p.temperature_C = f.temperature[p.cv] - 273.15;
        p.rise = p.temperature_C - f.ambient_C;
        p.missing.reset();
    }
    return probes;
}
} // namespace detail

Failure query_points(FieldViewV1 f,
                     std::span<const Request> requests,
                     std::ostream& out,
                     std::span<const CorrespondenceV1> mappings) {
    return detail::guarded([&] {
        auto dies = detail::prepare(f);
        auto probes = detail::read_points(f, dies, requests, mappings);
        detail::write_probes(out, probes);
    });
}
Failure lookup_saved_points(std::span<const Saved> saved,
                            std::span<const Request> requests,
                            std::ostream& out) {
    return detail::guarded([&] {
        std::map<Key, const Saved*> index;
        for (const auto& s : saved) {
            detail::check_key(s.key);
            if (s.cv > detail::max_json_integer || s.parts.empty() ||
                s.parts.back() > detail::max_json_integer ||
                std::adjacent_find(s.parts.begin(), s.parts.end(), std::greater_equal<>{}) !=
                    s.parts.end() ||
                !std::isfinite(s.temperature_C) || !std::isfinite(s.rise_ambient_K) ||
                !index.emplace(s.key, &s).second)
                detail::invalid("/saved", "duplicate key or invalid saved point");
        }
        auto probes = detail::requests_by_key(requests);
        for (auto& p : probes) {
            auto it = index.find(p.key);
            if (it == index.end()) {
                p.missing->reason = "point not saved for this result and key";
                continue;
            }
            const auto& s = *it->second;
            p.cv = s.cv;
            p.parts = s.parts;
            p.temperature_C = s.temperature_C;
            p.rise = s.rise_ambient_K;
            p.missing.reset();
        }
        detail::write_probes(out, probes);
    });
}
} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1
