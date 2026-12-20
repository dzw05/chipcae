#include "detail.hpp"

#include <Kokkos_Core.hpp>

namespace chipcae::solvers::struct_thermal::screen_perdie::v1 {
namespace detail {
namespace {
constexpr Id tile = 16384, block = 128;

void require_runtime() {
    if (!Kokkos::is_initialized() || Kokkos::is_finalized())
        throw Error{"EXECUTION_FAILED", "/field", "caller must initialize Kokkos"};
}

struct Sum {
    double value = 0, correction = 0;
    KOKKOS_INLINE_FUNCTION void add(double x) {
        const double next = value + x;
        correction += (value >= x) ? (value - next) + x : (x - next) + value;
        value = next;
    }
    double total() const { return value + correction; }
};
struct Totals {
    Sum volume, energy, power;
    void merge(const Totals& b) {
        volume.add(b.volume.total());
        energy.add(b.energy.total());
        power.add(b.power.total());
    }
};
struct Sample {
    double volume, temperature, power;
};

// A work item owns one fixed block, independent of scheduling and I/O chunk size.
// Only block results cross back to the host for the ordered final reduction.
void accumulate(const Field& f, Die& die) {
    require_runtime();
    const Id capacity = std::min(tile, die.region->parts.size());
    Kokkos::View<Sample*> samples("perdie.samples", capacity);
    Kokkos::View<Totals*> sums("perdie.sums", (capacity + block - 1) / block);
    auto host = Kokkos::create_mirror_view(samples);
    auto partial = Kokkos::create_mirror_view(sums);
    Totals total;
    Id count = 0;
    auto flush = [&] {
        const Id n = count, blocks = (n + block - 1) / block;
        Kokkos::deep_copy(samples, host);
        Kokkos::parallel_for(
            "perdie.weight", Kokkos::RangePolicy<>(0, blocks), KOKKOS_LAMBDA(Id b) {
                Totals result{};
                for (Id i = b * block; i < (b + 1) * block && i < n; ++i) {
                    const Sample x = samples(i);
                    result.volume.add(x.volume);
                    result.energy.add(x.temperature * x.volume);
                    result.power.add(x.power);
                }
                sums(b) = result;
            });
        Kokkos::deep_copy(partial, sums);
        for (Id i = 0; i < blocks; ++i)
            total.merge(partial(i));
        count = 0;
    };
    for (Id c = 0; c < f.region.size(); ++c) {
        if (f.region[c] != die.region->id)
            continue;
        host(count++) = {f.volume_m3[c], f.temperature[c], f.loads.source_W[c]};
        die.peak.consider(f, candidate(f, c, &die.fallback));
        if (count == capacity)
            flush();
    }
    if (count)
        flush();
    die.volume = total.volume.total();
    die.watts = total.power.total();
    die.mean_K = total.energy.total() / die.volume;
    if (!die.peak.best || !(die.volume > 0) || !std::isfinite(die.volume) || !(die.mean_K > 0) ||
        !std::isfinite(die.mean_K) || !std::isfinite(die.watts))
        invalid("/cv", "empty support or arithmetic overflow");
}
} // namespace

void convert_rise(std::span<const double> rise, double reference, std::span<double> out) {
    require_runtime();
    Kokkos::View<double*> values("perdie.rise", std::min(tile, rise.size()));
    auto host = Kokkos::create_mirror_view(values);
    for (Id start = 0; start < rise.size(); start += tile) {
        Id n = std::min(tile, rise.size() - start);
        std::copy_n(rise.data() + start, n, host.data());
        Kokkos::deep_copy(values, host);
        Kokkos::parallel_for(
            "perdie.absolute_K", Kokkos::RangePolicy<>(0, n), KOKKOS_LAMBDA(Id i) {
                values(i) += reference;
            });
        Kokkos::deep_copy(host, values);
        std::copy_n(host.data(), n, out.data() + start);
    }
}
Candidate candidate(const Field& f, Id cv, bool* fallback) {
    auto xyz = f.centroid_m[cv];
    const auto parts = support(f, cv);
    if (parts.size() > 1 &&
        !std::ranges::any_of(parts, [&](Id e) { return contains(f.parts[e], xyz); })) {
        xyz = center(f.parts[parts.front()]);
        if (fallback)
            *fallback = true;
    }
    return {cv, xyz};
}
bool precedes(const Field& f, const Candidate& a, const Candidate& b) {
    // Each run belongs to a single die and material side. Part rows are
    // strictly ordered by support key, and CV supports are disjoint.
    if (f.temperature[a.cv] != f.temperature[b.cv])
        return f.temperature[a.cv] > f.temperature[b.cv];
    if (a.xyz_m != b.xyz_m)
        return a.xyz_m < b.xyz_m;
    return support(f, a.cv).front() < support(f, b.cv).front();
}
void Peak::consider(const Field& f, Candidate point) {
    if (!best || f.temperature[point.cv] > f.temperature[best->cv]) {
        best = point;
        tied = false;
    } else if (f.temperature[point.cv] == f.temperature[best->cv]) {
        tied = true;
        if (precedes(f, point, *best))
            best = point;
    }
}
Dies prepare(const Field& f) {
    check_geometry(f, false);
    Dies dies;
    for (const auto& r : f.bindings) {
        if (!r.die)
            continue;
        auto s = std::ranges::find(f.loads.sources, *r.die, &Source::die);
        dies.push_back(Die{&r, &*s});
    }
    std::ranges::sort(dies, {}, [](const Die& d) -> const std::string& { return d.source->die; });
    double watts = 0;
    for (auto& d : dies) {
        accumulate(f, d);
        watts += d.watts;
        if (!std::isfinite(watts))
            invalid("/cv/source_W", "total injected power overflow");
        outside_spot(f, d);
    }
    return dies;
}
} // namespace detail

Failure validate(FieldViewV1 f) {
    return detail::guarded([&] { detail::prepare(f); });
}
Failure summarize_dies(FieldViewV1 f,
                       std::span<const Request> requests,
                       std::ostream& out,
                       OutputOptions options,
                       std::span<const CorrespondenceV1> mappings) {
    return detail::guarded([&] {
        if (!options.chunk)
            detail::invalid("/chunk", "zero run length");
        auto dies = detail::prepare(f);
        auto probes = detail::read_points(f, dies, requests, mappings);
        detail::write_report(f, dies, probes, out, options);
    });
}
} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1
