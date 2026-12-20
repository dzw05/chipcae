#include "detail.hpp"

namespace chipcae::solvers::struct_thermal::screen_perdie::v1 {
namespace detail {
namespace {
void check_key(const Key& key) {
    if (!identifier(key.result) || !identifier(key.die) || !identifier(key.side) ||
        (key.frame != "design" && key.frame != "material") || key.read_method != "cv-cell/1" ||
        !finite(key.xyz_um))
        invalid("/probes/key", "missing identity, invalid coordinates, frame or read method");
}
} // namespace

void ProbePlan::check() const {
    for (const auto& r : requests) {
        check_key(r.key);
        if (!identifier(r.origin))
            invalid("/probes/origins", "invalid origin");
    }
    for (const auto& m : mappings) {
        check_key(m.material_key);
        if (m.material_key.frame != "material" || !identifier(m.version) ||
            !identifier(m.target_side) || !finite(m.design_xyz_um))
            invalid("/correspondence", "invalid or unversioned material mapping");
    }
    for (const auto& s : saved) {
        check_key(s.key);
        if (s.cv > max_json_integer || s.parts.empty() || s.parts.back() > max_json_integer ||
            std::adjacent_find(s.parts.begin(), s.parts.end(), std::greater_equal<>{}) !=
                s.parts.end() ||
            !std::isfinite(s.temperature_C) || !std::isfinite(s.rise_ambient_K))
            invalid("/saved", "invalid saved point");
        if (s.resolved && (!identifier(s.resolved->side) || !finite(s.resolved->xyz_um) ||
                           (s.key.frame == "design" && (s.key.side != s.resolved->side ||
                                                        s.key.xyz_um != s.resolved->xyz_um))))
            invalid("/saved", "inconsistent saved point location");
    }
}
const Key& ProbePlan::key(Id i) const {
    if (i < requests.size())
        return requests[i].key;
    i -= requests.size();
    return field ? mappings[i].material_key : saved[i].key;
}
bool ProbePlan::less(Id a, Id b) const {
    if (key(a) != key(b))
        return key(a) < key(b);
    // Place the lookup row before the first origin of the same key.
    if (a >= requests.size() || b >= requests.size())
        return a > b;
    return requests[a].origin < requests[b].origin;
}
std::vector<Id> locate(const Field& f, const Region& region, const XYZ& xyz_m) {
    std::vector<Id> parts;
    if (f.method == "cc_struct_tpfa/1") {
        // Closed cells. For a grid plane both adjacent intervals qualify.
        const std::array axes{f.x_m, f.y_m, f.z_m};
        std::array<Id, 3> begin, end;
        for (Id d = 0; d < 3; ++d) {
            auto axis = axes[d];
            if (xyz_m[d] < axis.front() || xyz_m[d] > axis.back())
                return {};
            auto first = std::lower_bound(axis.begin() + 1, axis.end(), xyz_m[d]);
            auto last = std::upper_bound(axis.begin(), axis.end() - 1, xyz_m[d]);
            begin[d] = static_cast<Id>(first - axis.begin() - 1);
            end[d] = static_cast<Id>(last - axis.begin());
        }
        for (Id i = begin[0]; i < end[0]; ++i)
            for (Id j = begin[1]; j < end[1]; ++j)
                for (Id k = begin[2]; k < end[2]; ++k) {
                    Id c = (j * f.shape[0] + i) * f.shape[2] + k;
                    if (f.region[c] == region.id)
                        parts.push_back(support(f, c).front());
                }
    } else {
        for (Id e : region.parts)
            if (contains(f.parts[e], xyz_m))
                parts.push_back(e);
    }
    // Checked part row order is precisely (elem_gid, subcell).
    std::ranges::sort(parts);
    return parts;
}
Reading ProbePlan::read(const Key& k, std::optional<Id> match, Id row) const {
    Reading p;
    p.side = k.side;
    p.xyz_um = k.xyz_um;
    auto unavailable = [&](std::string reason) {
        p.missing = Error{"POINT_MISSING", "/probes/" + std::to_string(row), std::move(reason)};
        return p;
    };
    if (!field) {
        if (!match)
            return unavailable("point not saved for this result and key");
        const auto& s = saved[*match];
        if (s.resolved) {
            p.side = s.resolved->side;
            p.xyz_um = s.resolved->xyz_um;
        } else if (k.frame == "material")
            return unavailable("resolved material point not saved");
        p.cv = s.cv;
        p.parts = s.parts;
        p.temperature_C = s.temperature_C;
        p.rise = s.rise_ambient_K;
        return p;
    }
    if (k.frame == "material") {
        if (!match)
            return unavailable("no material correspondence");
        p.side = mappings[*match].target_side;
        p.xyz_um = mappings[*match].design_xyz_um;
    }
    auto die = std::ranges::find_if(*dies, [&](const auto& d) { return d.source->die == k.die; });
    if (die == dies->end() || die->region->side != p.side)
        return unavailable("no matching material side");
    p.parts = locate(*field, *die->region, scale(p.xyz_um, 1e-6));
    if (p.parts.empty())
        return unavailable("no support at requested location");
    p.cv = field->parts[p.parts.front()].cv_id;
    p.temperature_C = field->temperature[p.cv] - 273.15;
    p.rise = p.temperature_C - field->ambient_C;
    return p;
}
} // namespace detail

Failure query_points(FieldViewV1 f,
                     std::span<const Request> requests,
                     std::ostream& out,
                     std::span<const CorrespondenceV1> mappings,
                     OutputOptions options) {
    return detail::guarded([&] {
        auto dies = detail::prepare(f);
        detail::write_report(out, {requests, mappings, {}, &f, &dies}, options, false);
    });
}
Failure lookup_saved_points(std::span<const Saved> saved,
                            std::span<const Request> requests,
                            std::ostream& out,
                            OutputOptions options) {
    return detail::guarded([&] {
        detail::write_report(out, {requests, {}, saved, nullptr, nullptr}, options, false);
    });
}
} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1
