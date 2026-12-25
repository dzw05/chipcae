#include "chipcae/screen_source/source_v1.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
namespace chipcae::screen_source::v1 {
Result integrate(const std::vector<double>& x,
                 const std::vector<double>& y,
                 const std::vector<double>& z,
                 const std::vector<Source>& sources) {
    Result r;
    if (!Kokkos::is_initialized()) {
        r.error = "/runtime: Kokkos initialization required";
        return r;
    }
    const std::array<const std::vector<double>*, 3> axes{&x, &y, &z};
    std::size_t count = 1;
    for (const auto* a : axes) {
        if (a->size() < 2) {
            r.error = "/axes: missing interval";
            return r;
        }
        for (std::size_t i = 0; i < a->size(); ++i)
            if (!std::isfinite((*a)[i]) || (i && !((*a)[i] > (*a)[i - 1]))) {
                r.error = "/axes: finite strictly increasing coordinates required";
                return r;
            }
        if (count > std::numeric_limits<std::size_t>::max() / (a->size() - 1)) {
            r.error = "/axes: cell count overflow";
            return r;
        }
        count *= a->size() - 1;
    }
    std::set<std::string> ids;
    for (const auto& s : sources) {
        double volume = 1;
        if (s.id.empty() || !ids.insert(s.id).second || !std::isfinite(s.power_W) ||
            s.power_W < 0) {
            r.error = s.id + " /source: invalid identity or power";
            return r;
        }
        for (std::size_t a = 0; a < 3; ++a) {
            double lo = s.bounds_m[2 * a], hi = s.bounds_m[2 * a + 1];
            if (!std::isfinite(lo) || !std::isfinite(hi) || !(hi > lo) || lo < axes[a]->front() ||
                hi > axes[a]->back()) {
                r.error = s.id + " /bounds_m: invalid support";
                return r;
            }
            volume *= hi - lo;
        }
        if (!std::isfinite(volume) || volume <= 0) {
            r.error = s.id + " /bounds_m: invalid volume";
            return r;
        }
    }
    r.source_W.assign(count, 0);
    r.q_vol.resize(count);
    r.load_moments.resize(count);
    const auto nx = x.size() - 1, nz = z.size() - 1;
    for (const auto& s : sources) {
        double volume = 1, integrated = 0, correction = 0;
        std::array<std::size_t, 3> begin{}, end{};
        for (std::size_t a = 0; a < 3; ++a) {
            const auto& v = *axes[a];
            volume *= s.bounds_m[2 * a + 1] - s.bounds_m[2 * a];
            begin[a] = static_cast<std::size_t>(
                std::upper_bound(v.begin(), v.end(), s.bounds_m[2 * a]) - v.begin() - 1);
            end[a] = static_cast<std::size_t>(
                std::lower_bound(v.begin(), v.end(), s.bounds_m[2 * a + 1]) - v.begin());
        }
        struct Intersection {
            std::size_t cell;
            double fraction;
            std::array<double, 3> center, gridcenter;
        };
        std::vector<Intersection> intersections;
        for (std::size_t j = begin[1]; j < end[1]; ++j)
            for (std::size_t i = begin[0]; i < end[0]; ++i)
                for (std::size_t k = begin[2]; k < end[2]; ++k) {
                    std::array<std::size_t, 3> ijk{i, j, k};
                    std::array<double, 3> center{}, gridcenter{};
                    double iv = 1;
                    for (std::size_t a = 0; a < 3; ++a) {
                        const auto& v = *axes[a];
                        auto n = ijk[a];
                        double lo = std::max(v[n], s.bounds_m[2 * a]);
                        double hi = std::min(v[n + 1], s.bounds_m[2 * a + 1]);
                        iv *= std::max(0., hi - lo);
                        center[a] = lo + (hi - lo) / 2;
                        gridcenter[a] = v[n] + (v[n + 1] - v[n]) / 2;
                    }
                    if (iv > 0)
                        intersections.push_back(
                            {(j * nx + i) * nz + k, iv / volume, center, gridcenter});
                }
        // One device item per actual intersection; deterministic host reduction in source/cell
        // order.
        const auto n = intersections.size();
        Kokkos::View<double*> fraction("intersection_fraction", n);
        Kokkos::View<double* [7]> injected("intersection_power_and_moments", n);
        Kokkos::View<double* [6]> centers("intersection_centers", n);
        auto hf = Kokkos::create_mirror_view(fraction);
        auto hc = Kokkos::create_mirror_view(centers);
        for (std::size_t t = 0; t < n; ++t) {
            hf(t) = intersections[t].fraction;
            for (std::size_t a = 0; a < 3; ++a) {
                hc(t, a) = intersections[t].center[a];
                hc(t, a + 3) = intersections[t].gridcenter[a];
            }
        }
        Kokkos::deep_copy(fraction, hf);
        Kokkos::deep_copy(centers, hc);
        const double watts = s.power_W;
        Kokkos::parallel_for(
            "source_intersections",
            Kokkos::RangePolicy<Kokkos::IndexType<std::size_t>>(0, n),
            KOKKOS_LAMBDA(std::size_t t) {
                double power = watts * fraction(t);
                injected(t, 0) = power;
                for (std::size_t a = 0; a < 6; ++a)
                    injected(t, a + 1) = power * centers(t, a);
            });
        auto hi = Kokkos::create_mirror_view_and_copy(Kokkos::HostSpace(), injected);
        for (std::size_t t = 0; t < n; ++t) {
            auto c = intersections[t].cell;
            r.source_W[c] += hi(t, 0);
            // Kahan summation of the actual injections in deterministic cell order.
            const double adjusted = hi(t, 0) - correction;
            const double next = integrated + adjusted;
            if (!std::isfinite(r.source_W[c]) || !std::isfinite(next)) {
                Result bad;
                bad.error = s.id + " /source: nonfinite injected power";
                return bad;
            }
            correction = (next - integrated) - adjusted;
            integrated = next;
            for (std::size_t a = 0; a < 3; ++a) {
                r.geometric_moment[a] += hi(t, a + 1);
                r.load_moment[a] += hi(t, a + 4);
                r.load_moments[c][a] += hi(t, a + 4);
                if (!std::isfinite(r.geometric_moment[a]) || !std::isfinite(r.load_moment[a]) ||
                    !std::isfinite(r.load_moments[c][a])) {
                    Result bad;
                    bad.error = s.id + " /source: nonfinite moment";
                    return bad;
                }
            }
        }
        r.integrated_W.push_back(integrated);
        r.support_m3.push_back(volume);
    }
    std::vector<double> volumes(count);
    for (std::size_t j = 0; j + 1 < y.size(); ++j)
        for (std::size_t i = 0; i + 1 < x.size(); ++i)
            for (std::size_t k = 0; k < nz; ++k) {
                auto c = (j * nx + i) * nz + k;
                double v = (x[i + 1] - x[i]) * (y[j + 1] - y[j]) * (z[k + 1] - z[k]);
                if (!std::isfinite(v) || v <= 0) {
                    Result bad;
                    bad.error = "/axes: invalid cell volume";
                    return bad;
                }
                volumes[c] = v;
            }
    // Runtime belongs to the embedding caller; the standalone driver initializes it.
    if (!Kokkos::is_initialized()) {
        Result bad;
        bad.error = "/runtime: Kokkos initialization required";
        return bad;
    }
    Kokkos::View<double*> power("source_power", count), volume("cell_volume", count),
        density("q_vol", count);
    auto hp = Kokkos::create_mirror_view(power);
    auto hv = Kokkos::create_mirror_view(volume);
    for (std::size_t c = 0; c < count; ++c) {
        hp(c) = r.source_W[c];
        hv(c) = volumes[c];
    }
    Kokkos::deep_copy(power, hp);
    Kokkos::deep_copy(volume, hv);
    Kokkos::parallel_for(
        "source_density",
        Kokkos::RangePolicy<Kokkos::IndexType<std::size_t>>(0, count),
        KOKKOS_LAMBDA(std::size_t c) { density(c) = power(c) / volume(c); });
    auto hd = Kokkos::create_mirror_view_and_copy(Kokkos::HostSpace(), density);
    for (std::size_t c = 0; c < count; ++c) {
        if (!std::isfinite(hd(c))) {
            Result bad;
            bad.error = "/q_vol/" + std::to_string(c) + ": nonfinite density";
            return bad;
        }
        r.q_vol[c] = hd(c);
    }
    return r;
}
} // namespace chipcae::screen_source::v1
