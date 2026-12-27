#include <Kokkos_Core.hpp>
#include <algorithm>
#include <chipcae/mesh/screen_local_refine/v1.hpp>
#include <cmath>
#include <set>
namespace chipcae::mesh::screen_local_refine {
ProjectionV1 project_sources(const PatchMeshV1& mesh, const std::vector<Source>& sources) {
    ProjectionV1 out;
    if (!mesh.ok || !Kokkos::is_initialized() || Kokkos::is_finalized())
        return out;
    // Invalid source boxes, including zero volume, fail explicitly with ok=false
    // and no entries; no partial projection is returned.
    std::set<std::string> ids;
    for (const auto& s : sources) {
        if (s.id.empty() || !ids.insert(s.id).second || !std::isfinite(s.density))
            return out;
        for (std::size_t d = 0; d < 3; ++d)
            if (!std::isfinite(s.box.lo[d]) || !std::isfinite(s.box.hi[d]) ||
                s.box.hi[d] <= s.box.lo[d])
                return out;
    }
    // Host geometry planning, then contiguous device numerical work. No parallel reduction.
    std::vector<double> density;
    std::vector<Vec> centers;
    for (std::size_t s = 0; s < sources.size(); ++s)
        for (std::size_t c = 0; c < mesh.cells.size(); ++c) {
            ProjectionEntry e;
            e.source = s;
            e.cell = c;
            e.volume = 1;
            for (std::size_t d = 0; d < 3; ++d) {
                double lo = std::max(sources[s].box.lo[d], mesh.cells[c].box.lo[d]),
                       hi = std::min(sources[s].box.hi[d], mesh.cells[c].box.hi[d]);
                e.volume *= std::max(0.0, hi - lo);
            }
            if (!std::isfinite(e.volume))
                return {};
            if (e.volume > 0) {
                // The intersection centroid exists only for a kept, positive overlap.
                for (std::size_t d = 0; d < 3; ++d) {
                    double lo = std::max(sources[s].box.lo[d], mesh.cells[c].box.lo[d]),
                           hi = std::min(sources[s].box.hi[d], mesh.cells[c].box.hi[d]);
                    e.center[d] = lo + (hi - lo) / 2;
                    if (!std::isfinite(e.center[d]))
                        return {};
                }
                out.entries.push_back(e);
                density.push_back(sources[s].density);
                Vec center;
                for (std::size_t d = 0; d < 3; ++d)
                    center[d] = mesh.cells[c].box.lo[d] +
                                (mesh.cells[c].box.hi[d] - mesh.cells[c].box.lo[d]) / 2;
                centers.push_back(center);
            }
        }
    {
        Kokkos::View<double* [11]> data("projection", out.entries.size());
        auto h = Kokkos::create_mirror_view(data);
        for (std::size_t i = 0; i < out.entries.size(); ++i) {
            h(i, 0) = out.entries[i].volume;
            h(i, 1) = density[i];
            for (std::size_t d = 0; d < 3; ++d) {
                h(i, 2 + d) = out.entries[i].center[d];
                h(i, 5 + d) = centers[i][d];
            }
        }
        Kokkos::deep_copy(data, h);
        Kokkos::parallel_for(
            "source moments",
            Kokkos::RangePolicy<Kokkos::DefaultExecutionSpace, Kokkos::IndexType<std::size_t>>(
                0, out.entries.size()),
            KOKKOS_LAMBDA(std::size_t i) {
                double p = data(i, 0) * data(i, 1);
                data(i, 1) = p;
                for (int d = 0; d < 3; ++d) {
                    // Read both centers before writing either moment back.
                    const double cell_center = data(i, 5 + d);
                    const double overlap_center = data(i, 2 + d);
                    data(i, 8 + d) = p * cell_center;
                    data(i, 5 + d) = p * overlap_center;
                }
            });
        Kokkos::deep_copy(h, data);
        for (std::size_t i = 0; i < out.entries.size(); ++i) {
            out.entries[i].power = h(i, 1);
            for (std::size_t d = 0; d < 3; ++d) {
                out.entries[i].geometric_moment[d] = h(i, 5 + d);
                out.entries[i].load_moment[d] = h(i, 8 + d);
            }
        }
    }
    for (const auto& e : out.entries) {
        if (!std::isfinite(e.volume) || !std::isfinite(e.power))
            return {};
        for (std::size_t d = 0; d < 3; ++d)
            if (!std::isfinite(e.center[d]) || !std::isfinite(e.geometric_moment[d]) ||
                !std::isfinite(e.load_moment[d]))
                return {};
    }
    out.ok = true;
    return out;
}
FaceSidesV1
recover_face_sides(double a, double k1, double d1, double k2, double d2, double t1, double t2) {
    for (double x : {a, k1, d1, k2, d2})
        if (!std::isfinite(x) || x <= 0)
            return {};
    if (!std::isfinite(t1) || !std::isfinite(t2))
        return {};
    // Outward is positive for heat leaving each respective cell toward the face.
    // The two outward powers sum to zero; the face normal points left to right.
    // Keep the face as two stable temperature jumps: subtracting a rounded
    // face temperature from t1 can erase the entire jump at large contrast.
    // Extended intermediates also preserve opposite large finite temperatures.
    const long double g1 = static_cast<long double>(a) * k1 / d1;
    const long double g2 = static_cast<long double>(a) * k2 / d2;
    if (!std::isfinite(g1) || !std::isfinite(g2) || g1 <= 0 || g2 <= 0)
        return {};
    const long double high = std::max(g1, g2);
    const long double w1 = g1 / high, w2 = g2 / high;
    const long double sum = w1 + w2;
    const long double left_jump = (w2 / sum) * (static_cast<long double>(t1) - t2);
    const long double right_jump = (w1 / sum) * (static_cast<long double>(t2) - t1);
    // Evaluate each constitutive law using its own conductance and jump.
    FaceSidesV1 out{true,
                    static_cast<double>((w1 / sum) * t1 + (w2 / sum) * t2),
                    static_cast<double>(g1 * left_jump),
                    static_cast<double>(g2 * right_jump)};
    if (!std::isfinite(out.temperature) || !std::isfinite(out.left_outward) ||
        !std::isfinite(out.right_outward))
        return {};
    const long double residual = static_cast<long double>(out.left_outward) + out.right_outward;
    const long double scale = std::max(std::abs(out.left_outward), std::abs(out.right_outward));
    // Roundoff bound for the independent products and their double conversions;
    // this is an arithmetic check, not an engineering acceptance tolerance.
    if (std::abs(residual) > 8 * std::numeric_limits<double>::epsilon() * scale)
        return {};
    return out;
}
} // namespace chipcae::mesh::screen_local_refine
