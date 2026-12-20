#include "detail.hpp"

#include <cstdint>
#include <limits>
#include <set>
#include <tuple>

namespace chipcae::solvers::struct_thermal::screen_perdie::v1 {
namespace detail {
bool identifier(std::string_view s) {
    if (s.empty())
        return false;
    // Reject overlong UTF-8, surrogate code points and truncated sequences.
    for (Id i = 0; i < s.size();) {
        unsigned char lead = s[i++];
        if (lead < 0x80)
            continue;
        if (lead < 0xc2 || lead > 0xf4)
            return false;
        unsigned count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (s.size() - i < count)
            return false;
        unsigned char second = s[i];
        if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second > 0x9f) ||
            (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second > 0x8f))
            return false;
        for (unsigned n = 0; n < count; ++n)
            if ((s[i++] & 0xc0) != 0x80)
                return false;
    }
    return true;
}
namespace {
using Axes = std::array<std::span<const double>, 3>;
Id check_sizes(const Field& f, const Axes& axes, bool structured) {
    Id cells = 1;
    for (Id n : f.shape) {
        if (!n || n >= std::numeric_limits<Id>::max() / cells)
            invalid("/shape", "empty or overflowing lattice");
        cells *= n;
    }
    for (Id d = 0; d < 3; ++d) {
        auto axis = axes[d];
        if (axis.size() != f.shape[d] + 1)
            invalid("/axes", "length mismatch");
        for (Id i = 0; i < axis.size(); ++i)
            if (!std::isfinite(axis[i] * 1e6) || (i && !(axis[i - 1] < axis[i])))
                invalid("/axes", "non-finite or non-increasing coordinate");
    }
    const Id c = f.temperature.size();
    if (!c || cells > max_json_integer || f.parts.size() != cells || c > cells ||
        (structured && cells != c) || f.volume_m3.size() != c || f.centroid_m.size() != c ||
        f.region.size() != c || f.loads.source_W.size() != c || f.part.size() != cells ||
        f.part_off.size() != c + 1)
        invalid("/cv", "inconsistent dimensions");
    if (f.part_off.front() != 0 || f.part_off.back() != cells)
        invalid("/cv/part_off", "invalid endpoints");
    for (Id i = 0; i < c; ++i)
        if (f.part_off[i] >= f.part_off[i + 1] || f.part_off[i + 1] > cells ||
            (structured && f.part_off[i + 1] != i + 1))
            invalid("/cv/part_off", "invalid CV support range");
    return cells;
}
Id axis_index(std::span<const double> axis, double x) {
    auto it = std::lower_bound(axis.begin(), axis.end(), x);
    if (it == axis.end() || !std::isfinite(x) || *it > x)
        invalid("/geometry", "off-axis boundary");
    return static_cast<Id>(it - axis.begin());
}
void check_bindings(const Field& f, const Axes& axes) {
    std::set<Id> ids;
    std::set<std::string_view> sides, dies, inputs, spots;
    std::vector<bool> seen(f.parts.size());
    for (const auto& r : f.bindings) {
        if (r.id > max_json_integer || !ids.insert(r.id).second || !identifier(r.material) ||
            !identifier(r.layer) || !identifier(r.side) || !sides.insert(r.side).second ||
            r.parts.empty())
            invalid("/regions",
                    "missing or duplicate region, material side, layer, material or support");
        if (r.die && (!identifier(*r.die) || !dies.insert(*r.die).second))
            invalid("/regions/die_id", "missing or duplicate die");
        Id count = 1;
        for (Id d = 0; d < 3; ++d) {
            const auto lo = axis_index(axes[d], r.lo_m[d]), hi = axis_index(axes[d], r.hi_m[d]);
            if (lo >= hi)
                invalid("/regions", "empty region bounds");
            count *= hi - lo;
        }
        // Unique lattice occupancy plus containment and count proves full die coverage.
        if (r.die && count != r.parts.size())
            invalid("/regions/parts", "incomplete die");
        for (Id e : r.parts) {
            if (e >= seen.size() || seen[e] || f.parts[e].region != r.id)
                invalid("/regions/parts", "conflicting support ownership");
            seen[e] = true;
            for (Id d = 0; d < 3; ++d)
                if (f.parts[e].lo_m[d] < r.lo_m[d] || f.parts[e].hi_m[d] > r.hi_m[d])
                    invalid("/regions/parts", "part crosses region boundary");
        }
    }
    if (dies.empty() || std::ranges::find(seen, false) != seen.end())
        invalid("/regions", "no dies or unbound part");
    double input = 0;
    for (const auto& source : f.loads.sources) {
        if (!dies.contains(source.die) || !inputs.insert(source.die).second ||
            !std::isfinite(source.input_W) || source.input_W < 0)
            invalid("/sources", "unknown or duplicate die or invalid power");
        input += source.input_W;
        const auto& r =
            *std::ranges::find_if(f.bindings, [&](const auto& b) { return b.die == source.die; });
        double total = 0;
        for (const auto& spot : source.active) {
            total += spot.power_W;
            if (!identifier(spot.id) || !spots.insert(spot.id).second || !(spot.power_W > 0) ||
                !std::isfinite(total) || !(source.input_W > 0))
                invalid("/spots", "duplicate identity or invalid active power");
            const auto& a = spot.rect_um;
            for (Id d = 0; d < 2; ++d) {
                if (!std::isfinite(a[d]) || !std::isfinite(a[d + 2]) || !(a[d] < a[d + 2]) ||
                    a[d] * 1e-6 < r.lo_m[d] || a[d + 2] * 1e-6 > r.hi_m[d] ||
                    !(a[d] * 1e-6 < a[d + 2] * 1e-6))
                    invalid("/spots/rect_um", "empty, nonfinite or out-of-die rectangle");
            }
        }
    }
    if (inputs != dies || !std::isfinite(input))
        invalid("/sources", "incomplete die inputs or overflow");
}

// Enclose the operations on the supplied binary64 corners with directed
// rounding bounds. Geometry consistency is independent of checker tolerances.
struct Interval {
    double lo = 0, hi = 0;
    static Interval rounded(double low, double high) {
        constexpr double inf = std::numeric_limits<double>::infinity();
        return {std::nextafter(low, -inf), std::nextafter(high, inf)};
    }
    Interval operator+(Interval b) const { return rounded(lo + b.lo, hi + b.hi); }
    Interval operator*(Interval b) const {
        return rounded(std::min(lo * b.lo, lo * b.hi), std::max(hi * b.lo, hi * b.hi));
    }
    bool contains(double x) const {
        return lo <= x && x <= hi && std::isfinite(lo) && std::isfinite(hi);
    }
};
void check_cv(const Field& f, Id c, bool structured, bool prototype, std::vector<bool>& occupied) {
    const auto [nx, ny, nz] = f.shape;
    if (!std::isfinite(f.temperature[c]) || (!prototype && !(f.temperature[c] > 0)) ||
        !std::isfinite(f.volume_m3[c]) || !(f.volume_m3[c] > 0) || !finite(f.centroid_m[c]) ||
        !std::isfinite(f.loads.source_W[c]) || f.loads.source_W[c] < 0)
        invalid("/cv", "invalid temperature, volume, centroid or injected power");
    Interval volume;
    std::array<Interval, 3> moment{};
    const Axes axes{f.x_m, f.y_m, f.z_m};
    Id previous = 0;
    for (Id e : support(f, c)) {
        if (e >= f.parts.size() || e + 1 <= previous)
            invalid("/cv/part", "invalid or unsorted support");
        previous = e + 1;
        const auto& p = f.parts[e];
        if (p.cv_id != c || p.region != f.region[c])
            invalid("/cv/part", "wrong inverse or cross-region CV");
        std::array<Id, 3> index = prototype ? std::array<Id, 3>{c / nz / ny, c / nz % ny, c % nz}
                                            : std::array<Id, 3>{c / nz % nx, c / nz / nx, c % nz};
        Interval v{1, 1};
        for (Id d = 0; d < 3; ++d) {
            if (!structured)
                index[d] = axis_index(axes[d], p.lo_m[d]);
            Id i = index[d];
            if (i >= f.shape[d] || p.lo_m[d] != axes[d][i] || p.hi_m[d] != axes[d][i + 1])
                invalid("/parts", "part does not match lattice cell");
            double width = p.hi_m[d] - p.lo_m[d];
            v = v * Interval::rounded(width, width);
        }
        if (!structured) {
            auto cell = (index[1] * nx + index[0]) * nz + index[2];
            if (occupied[cell])
                invalid("/parts", "overlap");
            occupied[cell] = true;
        }
        if (!(v.lo > 0) || !std::isfinite(v.hi))
            invalid("/parts", "invalid box volume");
        volume = volume + v;
        auto midpoint = center(p);
        for (Id d = 0; d < 3; ++d)
            moment[d] = moment[d] + Interval::rounded(midpoint[d], midpoint[d]) * v;
    }
    if (!volume.contains(f.volume_m3[c]) || !(volume.lo > 0))
        invalid("/cv/volume_m3", "inconsistent support volume");
    for (Id d = 0; d < 3; ++d) {
        auto limits = moment[d] * Interval::rounded(1 / volume.hi, 1 / volume.lo);
        if (!limits.contains(f.centroid_m[c][d]))
            invalid("/cv/centroid_m", "inconsistent support centroid");
    }
}
} // namespace
void check_geometry(const Field& f, bool prototype) {
    const bool structured = f.method == "cc_struct_tpfa/1";
    if (!structured && (prototype || f.method != "fvm_hmm_face/1"))
        invalid("/method", "unsupported field layout");
    if (f.temperature_kind.empty())
        throw Error{"REFERENCE_MISSING", "/temperature_kind", "unknown temperature basis"};
    if (f.temperature_kind != (prototype ? "rise" : "absolute_K") || !std::isfinite(f.ambient_C) ||
        f.ambient_C <= -273.15)
        invalid("/temperature_kind", "invalid temperature basis or ambient");
    Axes axes{f.x_m, f.y_m, f.z_m};
    Id n = check_sizes(f, axes, structured);
    for (Id e = 0; e < n; ++e) {
        const auto& p = f.parts[e];
        if ((structured && p.subcell != 0) ||
            p.elem_gid > std::numeric_limits<std::int64_t>::max() ||
            p.subcell > std::numeric_limits<std::int64_t>::max() ||
            (e && std::tie(f.parts[e - 1].elem_gid, f.parts[e - 1].subcell) >=
                      std::tie(p.elem_gid, p.subcell)))
            invalid("/parts", "invalid or nonascending support key");
    }
    std::vector<bool> occupied(structured ? 0 : n);
    for (Id c = 0; c < f.temperature.size(); ++c)
        check_cv(f, c, structured, prototype, occupied);
    check_bindings(f, axes);
}
} // namespace detail

Normalized normalize(PrototypeArrayViewV1 p) {
    Normalized result;
    auto error = detail::guarded([&] {
        if (!p.reference_K)
            throw Error{"REFERENCE_MISSING", "/reference_K", "rise needs a reference"};
        if (!std::isfinite(*p.reference_K) || !(*p.reference_K > 0))
            detail::invalid("/reference_K", "invalid reference");
        if (p.layout != "ijk")
            detail::invalid("/layout", "expected prototype ijk");
        const auto& f = p.arrays;
        detail::check_geometry(f, true);
        FieldV1 dst;
        dst.ambient_C = f.ambient_C;
        dst.shape = f.shape;
        const auto [nx, ny, nz] = f.shape;
        const Id n = f.temperature.size();
        dst.x_m.assign(f.x_m.begin(), f.x_m.end());
        dst.y_m.assign(f.y_m.begin(), f.y_m.end());
        dst.z_m.assign(f.z_m.begin(), f.z_m.end());
        dst.bindings.assign(f.bindings.begin(), f.bindings.end());
        dst.sources.assign(f.loads.sources.begin(), f.loads.sources.end());
        dst.parts.assign(f.parts.begin(), f.parts.end());
        dst.part_off.resize(n + 1);
        std::iota(dst.part_off.begin(), dst.part_off.end(), Id{0});
        dst.temperature.resize(n);
        dst.volume_m3.resize(n);
        dst.centroid_m.resize(n);
        dst.source_W.resize(n);
        dst.region.resize(n);
        dst.part.resize(n);
        for (Id i = 0; i < nx; ++i)
            for (Id j = 0; j < ny; ++j)
                for (Id k = 0; k < nz; ++k) {
                    const Id from = (i * ny + j) * nz + k, c = (j * nx + i) * nz + k;
                    dst.temperature[c] = f.temperature[from];
                    dst.volume_m3[c] = f.volume_m3[from];
                    dst.centroid_m[c] = f.centroid_m[from];
                    dst.source_W[c] = f.loads.source_W[from];
                    dst.region[c] = f.region[from];
                    dst.part[c] = f.part[from];
                    dst.parts[dst.part[c]].cv_id = c;
                }
        detail::convert_rise(dst.temperature, *p.reference_K, dst.temperature);
        if (auto invalid = validate(dst.view()))
            throw *invalid;
        result.field = std::move(dst);
    });
    if (error)
        result.error = std::move(*error);
    return result;
}
} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1
