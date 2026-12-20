#include "source.hpp"

#include <cmath>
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
    long double bottom = 0, top = 0;
    const double ambient = p.ambient_K - p.bottom_K;
    for (std::size_t c = 0; c < r.rise.size(); ++c) {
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
            const double g = area / (.5 * width[d] / conductivity(c, d));
            if (i == 0) {
                double q = d == 2 ? g * u : 0;
                if (d == 2)
                    bottom += q;
                a.cell_W[c] += q;
                if (o.face)
                    o.face({c, d, int(2 * d + 1), d == 2 ? 0 : u, q, 0});
            }
            if (i + 2 < axis.size()) {
                const auto t = c + step[d];
                const double other = area / (.5 * (axis[i + 2] - axis[i + 1]) / conductivity(t, d));
                // Recover the common face first. Independent outward fluxes
                // expose jump errors that antisymmetric copies would hide.
                const long double v =
                    u + (static_cast<long double>(r.rise[t]) - u) * other / (g + other);
                double q = double(g * (u - v)), back = double(other * (r.rise[t] - v));
                a.cell_W[c] += q;
                a.cell_W[t] += back;
                a.max_jump_W = std::max(a.max_jump_W, std::abs(q + back));
                if (o.face)
                    o.face({c, d, 0, double(v), q, back});
            } else {
                const long double convection = static_cast<long double>(p.h) * area;
                const long double delta =
                    d == 2 ? (static_cast<long double>(u) - ambient) * g / (g + convection) : 0;
                const long double v = d == 2 ? static_cast<long double>(ambient) + delta : u;
                double q = d == 2 ? double(convection * delta) : 0;
                a.cell_W[c] += q;
                if (d == 2) {
                    top += q;
                    a.max_robin_error_W =
                        std::max(a.max_robin_error_W, std::abs(q - double(g * (u - v))));
                }
                if (o.face)
                    o.face({c, d, int(2 * d + 2), double(v), q, 0});
            }
        }
        double defect = std::abs(a.cell_W[c]);
        if (!std::isfinite(defect))
            return mesh::Error{"audit", "nonfinite flux"};
        if (defect > a.max_cell_W) {
            a.max_cell_W = defect;
            a.worst_cell = c;
        }
    }
    stage.next("audit_gate");
    a.side_W[4] = double(bottom);
    a.side_W[5] = double(top);
    a.external_W = double(bottom + top);
    a.global_W = double(bottom + top - a.injected_W);
    if (!(a.max_robin_error_W < 1e-8 && a.max_cell_W < 1e-8 && std::abs(a.global_W) < 1e-9 &&
          std::abs(a.injected_W - a.input_W) < 1e-9))
        return mesh::Error{"audit", "heat balance failed"};
    return std::move(r);
}
} // namespace chipcae::solvers::struct_thermal::detail
