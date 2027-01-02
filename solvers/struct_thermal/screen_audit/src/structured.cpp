#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
namespace {
std::array<std::size_t, 3> shape(const StructuredProductionViewV1& v) {
    return {v.axes[0].size() - 1, v.axes[1].size() - 1, v.axes[2].size() - 1};
}
std::array<std::size_t, 3> position(std::size_t c, std::array<std::size_t, 3> n) {
    return {c / n[2] % n[0], c / (n[0] * n[2]), c % n[2]};
}
std::size_t tensor_at(const StructuredProductionViewV1& v, std::array<std::size_t, 3> p) {
    for (const auto& b : v.blocks)
        if (p[0] >= b.bounds[0] && p[0] < b.bounds[1] && p[1] >= b.bounds[2] &&
            p[1] < b.bounds[3] && p[2] >= b.bounds[4] && p[2] < b.bounds[5])
            return static_cast<std::size_t>(b.tensor);
    return v.tensors.size();
}
} // namespace
Error validate(const StructuredProductionViewV1& v) {
    for (auto axis : v.axes) {
        if (axis.size() < 2)
            return {"validate", "axis length"};
        for (std::size_t i = 0; i < axis.size(); ++i)
            if (!std::isfinite(axis[i]) || (i && axis[i] <= axis[i - 1]))
                return {"validate", "axis order or nonfinite"};
    }
    if (auto e = validate_metadata(v))
        return e;
    auto n = shape(v);
    std::size_t count;
    if (auto e = checked_shape(n, count))
        return e;
    for (auto a : {v.rhs, v.x, v.source, v.G[0], v.G[1], v.G[2], v.volume_m3}) {
        if (a.size() != count)
            return {"validate", "cell array shape"};
        for (auto x : a)
            if (!std::isfinite(x))
                return {"validate", "nonfinite cell value"};
    }
    for (double volume : v.volume_m3)
        if (!(volume > 0))
            return {"validate", "nonpositive production volume"};
    for (double x : {v.reference_K, v.bottom_K, v.ambient_K, v.h, v.rated_W})
        if (!std::isfinite(x))
            return {"validate", "nonfinite boundary value"};
    if (v.reference_K <= 0 || v.bottom_K <= 0 || v.ambient_K <= 0 || v.h <= 0)
        return {"validate", "invalid absolute temperature or convection"};
    if (v.blocks.empty() || v.tensors.empty())
        return {"validate", "missing blocks or tensors"};
    for (auto t : v.tensors) {
        if (t.kind > 1)
            return {"validate", "tensor kind"};
        for (auto k : t.k)
            if (!(k > 0) || !std::isfinite(k))
                return {"validate", "conductivity"};
        if (t.kind == 0 && (t.k[0] != t.k[1] || t.k[1] != t.k[2]))
            return {"validate", "scalar conductivity"};
    }
    std::size_t covered = 0;
    for (std::size_t i = 0; i < v.blocks.size(); ++i) {
        const auto& b = v.blocks[i];
        if (b.id != static_cast<std::int64_t>(i) || b.region < 0 || b.tensor < 0 ||
            static_cast<std::size_t>(b.tensor) >= v.tensors.size() || b.source_id < -1)
            return {"validate", "block identity/reference"};
        std::size_t volume = 1;
        for (std::size_t a = 0; a < 3; ++a) {
            if (b.bounds[2 * a] >= b.bounds[2 * a + 1] || b.bounds[2 * a + 1] > n[a])
                return {"validate", "block bounds"};
            volume *= b.bounds[2 * a + 1] - b.bounds[2 * a];
        }
        if (covered > count - volume)
            return {"validate", "overcoverage"};
        covered += volume;
        for (std::size_t j = 0; j < i; ++j) {
            bool overlap = true;
            for (std::size_t a = 0; a < 3; ++a)
                overlap =
                    overlap && std::max(b.bounds[2 * a], v.blocks[j].bounds[2 * a]) <
                                   std::min(b.bounds[2 * a + 1], v.blocks[j].bounds[2 * a + 1]);
            if (overlap)
                return {"validate", "overlapping blocks"};
        }
    }
    if (covered != count)
        return {"validate", "block coverage hole"};
    auto directions = v.directions;
    std::sort(directions.begin(), directions.end());
    for (std::size_t a = 0; a < 6; ++a)
        if (directions[a] != a)
            return {"validate", "invalid direction order"};
    if (v.order_json.empty() || v.mg_json.empty() || v.binding_json.empty())
        return {"validate", "missing actual order/mg/binding"};
    std::vector<double> expected(v.source.begin(), v.source.end());
    std::pair<std::size_t, unsigned> previous{};
    std::size_t boundary_count = 0;
    for (std::size_t c = 0; c < count; ++c) {
        auto p = position(c, n);
        for (std::size_t a = 0; a < 3; ++a) {
            double g = v.G[a][c];
            if ((p[a] + 1 == n[a] && g != 0) || (p[a] + 1 < n[a] && !(g > 0)))
                return {"validate", "invalid positive-direction G"};
            boundary_count += (p[a] == 0) + (p[a] + 1 == n[a]);
        }
    }
    if (v.boundary.size() != boundary_count)
        return {"validate", "boundary count"};
    for (std::size_t i = 0; i < v.boundary.size(); ++i) {
        const auto& b = v.boundary[i];
        auto key = std::pair<std::size_t, unsigned>{b.cv, b.side};
        if (b.cv >= count || b.side < 1 || b.side > 6 || (i && key <= previous) ||
            !std::isfinite(b.diag) || !std::isfinite(b.rhs) || b.diag < 0)
            return {"validate", "invalid boundary entry"};
        previous = key;
        auto p = position(b.cv, n);
        auto a = (b.side - 1) / 2;
        if ((b.side % 2 && p[a] != 0) || (!(b.side % 2) && p[a] + 1 != n[a]))
            return {"validate", "boundary side mismatch"};
        if (b.side <= 4 && (b.diag != 0 || b.rhs != 0))
            return {"validate", "nonzero adiabatic production term"};
        expected[b.cv] += b.rhs;
    }
    for (std::size_t c = 0; c < count; ++c)
        if (static_cast<double>(expected[c]) != v.rhs[c])
            return {"validate", "rhs differs from supplied source and boundary terms"};
    return {};
}
Error replay_and_recover(const StructuredProductionViewV1& v,
                         StructuredResultV1& r,
                         const std::function<Error(const FaceEvidenceV1&)>& sink) {
    if (auto e = validate(v))
        return e;
    r = StructuredResultV1{};
    auto n = shape(v);
    auto count = v.x.size();
    r.cell_balance.assign(count, 0);
    r.residual.resize(count);
    auto add = [](double& sum, double& correction, double x) {
        const double t = sum + x;
        correction += std::abs(sum) >= std::abs(x) ? (sum - t) + x : (x - t) + sum;
        sum = t;
    };
    std::vector<double> cell(count), cell_correction(count);
    std::array<double, 6> side_correction{};
    for (std::size_t c = 0; c < count; ++c)
        cell[c] = -v.source[c];
    const std::array<std::size_t, 3> step{n[2], n[0] * n[2], 1};
    double jumps = 0, jump_correction = 0;
    // Each norm is represented as scale * sqrt(ssq), without forming that product.
    double rs = 0, bs = 0, rq = 1, bq = 1;
    auto norm_add = [](double value, double& scale, double& ssq) {
        value = std::abs(value);
        if (value == 0)
            return;
        if (scale < value) {
            const double ratio = scale / value;
            ssq = 1 + ssq * ratio * ratio;
            scale = value;
        } else {
            const double ratio = value / scale;
            ssq += ratio * ratio;
        }
    };
    r.zero_rhs = true;
    for (std::size_t c = 0; c < count; ++c) {
        auto p = position(c, n);
        double sum = 0, correction = 0;
        auto add = [&](double x) {
            const double t = sum + x;
            correction += std::abs(sum) >= std::abs(x) ? (sum - t) + x : (x - t) + sum;
            sum = t;
        };
        for (auto direction : v.directions) {
            auto a = direction / 2;
            bool positive = direction % 2;
            if ((positive && p[a] + 1 < n[a]) || (!positive && p[a] > 0)) {
                auto d = positive ? c + step[a] : c - step[a];
                auto g = v.G[a][positive ? c : d];
                add(g * (v.x[c] - v.x[d]));
            } else {
                auto side = static_cast<unsigned char>(direction + 1);
                auto b = std::lower_bound(v.boundary.begin(),
                                          v.boundary.end(),
                                          std::pair{c, side},
                                          [](const StructuredBoundaryV1& x, const auto& key) {
                                              return std::pair{x.cv, x.side} < key;
                                          });
                if (b == v.boundary.end() || b->cv != c || b->side != side)
                    return {"replay", "missing boundary"};
                add(b->diag * v.x[c]);
            }
        }
        double d = v.rhs[c] - sum - correction;
        r.residual[c] = static_cast<double>(d);
        if (!std::isfinite(d))
            return {"replay", "nonfinite derived residual"};
        norm_add(d, rs, rq);
        norm_add(v.rhs[c], bs, bq);
        if (v.rhs[c] != 0)
            r.zero_rhs = false;
    }
    r.residual_relative = r.zero_rhs ? rs * std::sqrt(rq) : (rs / bs) * std::sqrt(rq / bq);
    if (!std::isfinite(r.residual_relative))
        return {"replay", "nonfinite derived norm"};
    auto error = enumerate(n, [&](const Face& f) {
        FaceEvidenceV1 e{};
        e.face = f;
        auto p = position(f.lo, n);
        std::array<double, 3> width;
        for (std::size_t a = 0; a < 3; ++a) {
            width[a] = v.axes[a][p[a] + 1] - v.axes[a][p[a]];
            e.centroid[a] = std::midpoint(v.axes[a][p[a]], v.axes[a][p[a] + 1]);
        }
        const auto a = f.axis;
        e.area = width[(a + 1) % 3] * width[(a + 2) % 3];
        e.centroid[a] = v.axes[a][a == 0 ? f.i : a == 1 ? f.j : f.k];
        e.normal[a] = f.side && f.side % 2 ? -1 : 1;
        e.g1 = e.area * v.tensors[tensor_at(v, p)].k[a] / (.5 * width[a]);
        if (f.hi >= 0) {
            auto hi = static_cast<std::size_t>(f.hi);
            auto q = position(hi, n);
            e.g2 = e.area * v.tensors[tensor_at(v, q)].k[a] /
                   (.5 * (v.axes[a][q[a] + 1] - v.axes[a][q[a]]));
            auto value = recover_internal(e.g1, e.g2, v.x[f.lo], v.x[hi]);
            e.exact_temperature = value.exact_xf + v.reference_K;
            e.exact_lo = value.exact_lo;
            e.exact_hi = value.exact_hi;
            e.temperature_K = static_cast<double>(e.exact_temperature);
            e.out_lo_W = value.out_lo_W;
            e.out_hi_W = value.out_hi_W;
            e.production_G = v.G[a][f.lo];
            e.independent_G = series_conductance(e.g1, e.g2);
            e.G_difference = e.production_G - e.independent_G;
            add(cell[hi], cell_correction[hi], e.out_hi_W);
            add(jumps, jump_correction, e.out_lo_W);
            add(jumps, jump_correction, e.out_hi_W);
        } else {
            auto value = recover_boundary(
                f.side, e.g1, v.h * e.area, v.x[f.lo], v.reference_K, v.bottom_K, v.ambient_K);
            e.exact_temperature = value.exact_xf + v.reference_K;
            e.exact_lo = value.exact_out;
            e.temperature_K = static_cast<double>(e.exact_temperature);
            e.out_lo_W = value.out_W;
            auto b = std::lower_bound(
                v.boundary.begin(),
                v.boundary.end(),
                std::pair{f.lo, static_cast<unsigned char>(f.side)},
                [](const auto& x, const auto& key) { return std::pair{x.cv, x.side} < key; });
            if (b == v.boundary.end() || b->cv != f.lo || b->side != f.side)
                return Error{"replay", "missing boundary"};
            e.boundary_diag_difference = b->diag - value.diag;
            e.boundary_rhs_difference = b->rhs - value.rhs;
            add(r.side_W[f.side - 1], side_correction[f.side - 1], e.out_lo_W);
        }
        add(cell[f.lo], cell_correction[f.lo], e.out_lo_W);
        for (double value : {e.area,
                             e.g1,
                             e.g2,
                             e.independent_G,
                             e.G_difference,
                             e.boundary_diag_difference,
                             e.boundary_rhs_difference})
            if (!std::isfinite(value))
                return Error{"recovery", "nonfinite derived face quantity"};
        if (!std::isfinite(e.out_lo_W) || !std::isfinite(e.out_hi_W) ||
            !std::isfinite(e.temperature_K))
            return Error{"recovery", "nonfinite recovery"};
        return sink(e);
    });
    if (error)
        return error;
    for (std::size_t c = 0; c < count; ++c)
        r.cell_balance[c] = cell[c] + cell_correction[c];
    for (std::size_t side = 0; side < 6; ++side)
        r.side_W[side] += side_correction[side];
    std::array<double, 1> jump{jumps + jump_correction};
    auto b = balance(r.side_W, v.source, v.rated_W, r.cell_balance, jump);
    r.global_W = b.global;
    r.external_minus_injected_W = b.external_minus_injected;
    r.cell_sum_W = b.cell_sum;
    r.internal_jump_sum_W = b.internal_jump_sum;
    r.argmax_cv = b.argmax;
    for (double value :
         {r.global_W, r.external_minus_injected_W, r.cell_sum_W, r.internal_jump_sum_W})
        if (!std::isfinite(value))
            return {"recovery", "nonfinite derived balance"};
    for (auto values : {std::span<const double>(r.cell_balance), std::span<const double>(r.side_W)})
        for (double value : values)
            if (!std::isfinite(value))
                return {"recovery", "nonfinite derived balance"};
    r.numerical_comparators_pass =
        v.native_exit == 0 && compare(Gate::residual, r.residual_relative) &&
        compare(Gate::global, r.global_W) && compare(Gate::cell, r.cell_balance[r.argmax_cv]) &&
        std::all_of(b.side_pass.begin(), b.side_pass.end(), [](bool x) { return x; });
    return {};
}
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
