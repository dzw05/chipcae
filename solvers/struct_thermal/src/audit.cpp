#include "boundary.hpp"
#include "source.hpp"

#include <cmath>
#include <limits>
#include <numeric>

namespace chipcae::solvers::struct_thermal::detail {
namespace {
// Stream the same intersections used by the device load kernel. Keep only
// per-source totals, not an O(number of intersections) ledger.
Load load(const Problem& p, const Options& o, std::size_t id) {
    Patch patch(p, p.sources[id]);
    const auto& [x, y, z, density] = patch;
    const Field* axes[] = {&p.x, &p.y, &p.z};
    long double volume = 0, watts = 0, geometry[3]{}, discrete[3]{};
    for (int i = x.begin; i < x.end; ++i)
        for (int j = y.begin; j < y.end; ++j)
            for (int k = z.begin; k < z.end; ++k) {
                Intersection rec{};
                rec.source = id;
                rec.cell = (i * (p.y.size() - 1) + j) * (p.z.size() - 1) + k;
                auto& s = rec.load;
                s.volume = x.length(p.x[i], p.x[i + 1]) * y.length(p.y[j], p.y[j + 1]) *
                           z.length(p.z[k], p.z[k + 1]);
                s.watts = s.volume * density;
                volume += s.volume;
                watts += s.watts;
                int loc[] = {i, j, k};
                for (int d = 0; d < 3; ++d) {
                    double a = (*axes[d])[loc[d]], b = (*axes[d])[loc[d] + 1];
                    rec.centroid[d] = std::midpoint(std::max(a, p.sources[id].lo[d]),
                                                    std::min(b, p.sources[id].hi[d]));
                    s.geometry_Wm[d] = s.watts * rec.centroid[d];
                    s.discrete_Wm[d] = s.watts * std::midpoint(a, b);
                    geometry[d] += s.geometry_Wm[d];
                    discrete[d] += s.discrete_Wm[d];
                }
                if (o.intersection)
                    o.intersection(rec);
            }
    Load total{};
    total.volume = double(volume);
    total.watts = double(watts);
    for (int d = 0; d < 3; ++d) {
        total.geometry_Wm[d] = double(geometry[d]);
        total.discrete_Wm[d] = double(discrete[d]);
    }
    return total;
}
} // namespace

mesh::Expected<Result> audit(const Problem& p, const Options& o, Result&& r, Timing* timing) {
    // Only legacy volume-source callers may omit the six faces.
    const bool legacy = p.boundaries.empty() && p.surface_sources.empty();
    const auto defaults = legacy ? legacy_faces(p) : std::vector<Boundary>{};
    const auto& faces = legacy ? defaults : p.boundaries;
    if (auto e = validate_faces(faces))
        return *e;
    Timer stage(detailed(timing), "intersections");
    auto& a = r.balance;
    long double input = 0;
    for (std::size_t s = 0; s < p.sources.size(); ++s) {
        r.loads.push_back(load(p, o, s));
        input += p.sources[s].watts;
    }
    a.input_W = double(input);
    stage.next("injected_sum");
    a.injected_W = double(std::accumulate(r.source_W.begin(), r.source_W.end(), 0.L));
    stage.next("cell_allocate");
    a.cell_W.resize(r.rise.size());
    stage.next("faces_and_defects");
    const Field* axes[] = {&p.x, &p.y, &p.z};
    const std::size_t ny = p.y.size() - 1, nz = p.z.size() - 1;
    const std::size_t step[] = {ny * nz, nz, 1};
    auto conductivity = [&](std::size_t c, int d) {
        const auto& m = p.materials[p.material[c]];
        return m.k[m.tensor == Tensor::scalar ? 0 : d];
    };
    // Recover the common face first. Independent outward fluxes expose
    // jump errors that antisymmetric copies would hide.
    auto interior = [&](std::size_t c, std::size_t d, std::size_t i, double area, double g) {
        const auto t = c + step[d];
        const auto& axis = *axes[d];
        const double other = area / (.5 * (axis[i + 2] - axis[i + 1]) / conductivity(t, d));
        const double u = r.rise[c];
        const long double v = u + (static_cast<long double>(r.rise[t]) - u) * other / (g + other);
        return Triple{double(v), double(g * (u - v)), double(other * (r.rise[t] - v))};
    };

    const std::size_t nx = p.x.size() - 1;
    const std::size_t slabs =
        o.face ? 1 : std::min<std::size_t>(nx, Kokkos::DefaultHostExecutionSpace().concurrency());
    std::vector<Balance> partial(slabs);

    std::array<Field, 6> exterior;
    for (int d = 0; d < 3; ++d) {
        const auto count = d == 0 ? ny * nz : d == 1 ? nx * nz : nx * ny;
        exterior[2 * d].resize(count);
        exterior[2 * d + 1].resize(count);
    }
    auto sweep = [&](std::size_t slab) {
        Balance local;
        const auto first = slab * nx / slabs;
        const auto begin = first * step[0], end = ((slab + 1) * nx / slabs) * step[0];
        // Each slab writes only its own cells. Recompute the incoming x
        // contribution at the seam, before any y or z contributions.
        if (first > 0) {
            const double dx = p.x[first] - p.x[first - 1];
            for (std::size_t c = begin - step[0]; c < begin; ++c) {
                const auto j = c / nz % ny, k = c % nz;
                const double area = (p.y[j + 1] - p.y[j]) * (p.z[k + 1] - p.z[k]);
                const double g = area / (.5 * dx / conductivity(c, 0));
                a.cell_W[c + step[0]] += interior(c, 0, first - 1, area, g)[2];
            }
        }
        for (std::size_t c = begin; c < end; ++c) {
            const std::size_t pos[] = {c / (ny * nz), c / nz % ny, c % nz};
            double width[3];
            for (int d = 0; d < 3; ++d)
                width[d] = (*axes[d])[pos[d] + 1] - (*axes[d])[pos[d]];
            a.cell_W[c] -= r.source_W[c];
            const double u = r.rise[c];
            for (std::size_t d = 0; d < 3; ++d) {
                auto i = pos[d];
                const Field& axis = *axes[d];
                const double area = width[(d + 1) % 3] * width[(d + 2) % 3];
                const double half = .5 * width[d] / conductivity(c, d);
                const double g = area / half;
                auto boundary = [&](std::size_t side) {
                    const auto& bc = faces[side];
                    const bool robin = bc.kind == BoundaryKind::convective;
                    const double conductance = bc.kind == BoundaryKind::adiabatic
                                                   ? 0
                                                   : area / (half + (robin ? 1 / bc.h : 0));
                    const double ambient = bc.temperature_K - p.bottom_K;
                    const double delta = u - ambient;
                    const double q = conductance * delta;
                    double rise = u;
                    if (robin) {
                        // Split the drop by resistance, independently of q. Form the smaller
                        // drop by scaling, never by subtracting nearly equal temperatures.
                        const long double film = 1.L / bc.h;
                        const bool strong = film < half;
                        const long double ratio = strong ? film / half : half / film;
                        const long double jump = static_cast<long double>(u) - ambient;
                        const long double large = jump / (1 + ratio);
                        const long double small = large * ratio;
                        const long double solid_drop = strong ? large : small;
                        const long double film_drop = strong ? small : large;
                        const auto solid_err = std::abs(q - area * (solid_drop / half));
                        const auto film_err = std::abs(q - area * (film_drop * bc.h));
                        const double error = std::isfinite(solid_err) && std::isfinite(film_err)
                                                 ? double(std::max(solid_err, film_err))
                                                 : std::numeric_limits<double>::infinity();
                        local.max_robin_error_W = std::max(local.max_robin_error_W, error);
                        rise = double(strong ? ambient + film_drop : u - solid_drop);
                    } else if (o.face) {
                        rise = u - q / g;
                    }
                    const auto index = d == 0   ? c % (ny * nz)
                                       : d == 1 ? pos[0] * nz + pos[2]
                                                : c / nz;
                    exterior[side][index] = q;
                    a.cell_W[c] += q;
                    if (o.face)
                        o.face({c, d, int(side + 1), rise, q, 0});
                };
                if (i == 0)
                    boundary(2 * d);
                if (i + 2 < axis.size()) {
                    const auto t = c + step[d];
                    auto [v, q, back] = interior(c, d, i, area, g);
                    a.cell_W[c] += q;
                    if (t < end)
                        a.cell_W[t] += back;
                    local.max_jump_W = std::max(local.max_jump_W, std::abs(q + back));
                    if (o.face)
                        o.face({c, d, 0, v, q, back});
                } else {
                    boundary(2 * d + 1);
                }
            }
            double defect = std::abs(a.cell_W[c]);
            if (!std::isfinite(defect)) {
                partial[slab].max_cell_W = defect;
                return;
            }
            if (defect > local.max_cell_W) {
                local.max_cell_W = defect;
                local.worst_cell = c;
            }
        }
        partial[slab] = std::move(local);
    };
    if (slabs == 1)
        sweep(0); // Face callbacks stay on the caller thread in CV order.
    else
        Kokkos::parallel_for("audit x slabs", HostRange(0, slabs), sweep);

    // Preserve the original long double addition order and first maximum.

    for (const auto& local : partial) {

        if (!std::isfinite(local.max_cell_W))
            return mesh::Error{"audit", "nonfinite flux"};
        if (local.max_cell_W > a.max_cell_W) {
            a.max_cell_W = local.max_cell_W;
            a.worst_cell = local.worst_cell;
        }
        a.max_jump_W = std::max(a.max_jump_W, local.max_jump_W);
        a.max_robin_error_W = std::max(a.max_robin_error_W, local.max_robin_error_W);
    }
    stage.next("audit_gate");
    long double external = 0;
    for (int side = 0; side < 6; ++side) {
        const auto sum = std::accumulate(exterior[side].begin(), exterior[side].end(), 0.L);
        a.side_W[side] = double(sum);
        external += sum;
    }
    a.external_W = double(external);
    a.global_W = a.external_W - a.injected_W;
    if (!(a.max_robin_error_W < 1e-8 && a.max_cell_W < 1e-8 && std::abs(a.global_W) < 1e-9 &&
          std::abs(a.injected_W - a.input_W) < 1e-9))
        return mesh::Error{"audit", "heat balance failed"};
    return std::move(r);
}
} // namespace chipcae::solvers::struct_thermal::detail
