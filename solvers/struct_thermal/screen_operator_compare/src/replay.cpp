#include "backend_v1.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace chipcae::screen_compare::v1 {
namespace {
// Dot2: carry the product and addition roundoff separately. Split both
// terms of G*(x_i-x_j), so even the subtraction is covered.
struct RowSum {
    double hi, lo = 0;
    void product(double a, double b) {
        const double p = a * b, t = hi + p, z = t - hi;
        lo += std::fma(a, b, -p) + ((hi - (t - z)) + (p - z));
        hi = t;
    }
    double value() const { return hi + lo; }
};

double norm(const Field& v) {
    return std::accumulate(
        v.begin(), v.end(), 0., [](double a, double b) { return std::hypot(a, b); });
}

struct Face {
    bool exterior;
    std::size_t neighbor;
    double stored, geometry, half, other;
};
using Faces = std::array<Face, 6>;
Faces faces(const Row& row, std::size_t c) {
    const auto& g = row.actual;
    const auto& axis = g.axes_m;
    const auto& stored = row.conductance;
    auto nx = axis[0].size() - 1, nz = axis[2].size() - 1;
    const std::array pos{c / nz % nx, c / nz / nx, c % nz};
    const std::array stride{nz, nx * nz, std::size_t{1}};
    Triple width;
    for (int d = 0; d < 3; ++d)
        width[d] = axis[d][pos[d] + 1] - axis[d][pos[d]];
    Faces result;
    for (int side = 0; side < 6; ++side) {
        auto d = side / 2;
        bool plus = side % 2;
        auto i = pos[d];
        bool outside = plus ? i + 2 == axis[d].size() : !i;
        auto area = width[(d + 1) % 3] * width[(d + 2) % 3];
        double half = area * g.k_W_mK[c][d] / (.5 * width[d]);
        Face f{outside, 0, 0, 0, half, 0};
        if (!outside) {
            auto j = plus ? i + 1 : i - 1;
            f.neighbor = plus ? c + stride[d] : c - stride[d];
            f.other = area * g.k_W_mK[f.neighbor][d] / (.5 * (axis[d][j + 1] - axis[d][j]));
            f.geometry = 1 / (1 / half + 1 / f.other);
            f.stored = stored.positive[d][plus ? c : f.neighbor];
        } else if (side == 4) {
            f.geometry = half;
            f.stored = stored.bottom[c / nz];
        } else if (side == 5) {
            f.other = area * g.h_W_m2K;
            f.geometry = 1 / (1 / half + 1 / f.other);
            f.stored = stored.top[c / nz];
        }
        if (plus && outside && std::fpclassify(stored.positive[d][c]) != FP_ZERO)
            throw std::runtime_error("nonzero absent neighbor");
        if ((!outside || d == 2) && !(f.stored > 0 && f.geometry > 0))
            throw std::runtime_error("nonpositive face");
        result[side] = f;
    }
    return result;
}

void residual(const Faces& star,
              std::size_t c,
              Solve& s,
              bool sparse,
              Field& independent,
              Field& flux,
              double ambient) {
    auto b = s.rhs_W[c], x = s.rise_K[c];
    RowSum r{b}, check{s.source_W[c]};
    if (star[5].exterior)
        check.product(star[5].geometry, ambient);
    double ordinary = 0;
    if (sparse) {
        // The native ELL7 diagonal is rounded once in this order.
        double diagonal = 0;
        for (auto& f : star)
            diagonal += f.stored;
        ordinary = diagonal * x;
        r.product(-diagonal, x);
    }
    for (std::size_t i = 0; i < 6; ++i) {
        const auto& f = star[i];
        double y = f.exterior ? 0. : s.rise_K[f.neighbor];
        if (sparse)
            ordinary -= f.stored * y;
        else {
            ordinary += f.stored * (x - y);
            r.product(-f.stored, x);
        }
        r.product(f.stored, y);
        check.product(-f.geometry, x);
        check.product(f.geometry, y);
        // Each visit computes its own outward value. No sign-copying.
        const long double face =
            f.other > 0 ? (static_cast<long double>(f.half) * x +
                           static_cast<long double>(f.other) * (f.exterior ? ambient : y)) /
                              (static_cast<long double>(f.half) + f.other)
                        : (i == 4 ? 0. : x);
        flux[6 * c + i] = double(f.half * (x - face));
    }
    s.ordinary_W[c] = b - ordinary;
    s.compensated_W[c] = r.value();
    independent[c] = check.value();
    s.temperature_K[c] += x;
}

// Independently integrate by overlapping fractions in contract order.
// Iterate only intersected indices even for many small disjoint patches.
Field project(const ComparisonInputV1& g, double scale) {
    const auto& axes = g.axes_m;
    const auto nx = axes[0].size() - 1, nz = axes[2].size() - 1;
    Field source(g.k_W_mK.size());
    for (const auto& s : g.sources) {
        std::array<std::size_t, 3> first, last;
        for (int d = 0; d < 3; ++d) {
            const auto& a = axes[d];
            first[d] = std::upper_bound(a.begin(), a.end(), s.lo_m[d]) - a.begin() - 1;
            last[d] = std::lower_bound(a.begin(), a.end(), s.hi_m[d]) - a.begin();
        }
        auto fraction = [&](int d, std::size_t i) {
            return (std::min(s.hi_m[d], axes[d][i + 1]) - std::max(s.lo_m[d], axes[d][i])) /
                   (s.hi_m[d] - s.lo_m[d]);
        };
        for (auto j = first[1]; j < last[1]; ++j)
            for (auto i = first[0]; i < last[0]; ++i)
                for (auto k = first[2]; k < last[2]; ++k)
                    source[(j * nx + i) * nz + k] +=
                        scale * s.watts * fraction(0, i) * fraction(1, j) * fraction(2, k);
    }
    return source;
}

void audit(Solve& s,
           const Field& independent,
           const Field& flux,
           const ComparisonInputV1& g,
           double scale) {
    const auto projected = project(g, scale);
    s.replay_source = difference(projected, s.source_W, "W");
    s.replay_flux = difference(flux, s.flux_W, "W");
    s.replay_residual = difference(independent, s.compensated_W, "W");
    auto& a = s.audit;
    std::array<long double, 6> external{};
    long double worst = 0;
    auto nx = g.axes_m[0].size() - 1, ny = g.axes_m[1].size() - 1, nz = g.axes_m[2].size() - 1;
    for (std::size_t c = 0; c < s.source_W.size(); ++c) {
        if ((projected[c] > 0) != (s.source_W[c] > 0) || s.source_W[c] < 0)
            throw std::runtime_error("source support mismatch");
        const auto i = c / nz % nx, j = c / nz / nx, k = c % nz;
        const std::array boundary{!i, i + 1 == nx, !j, j + 1 == ny, !k, k + 1 == nz};
        long double imbalance = -s.source_W[c];
        for (int d = 0; d < 6; ++d) {
            auto q = s.flux_W[6 * c + d];
            imbalance += q;
            if (boundary[d])
                external[d] += q;
        }
        if (std::abs(imbalance) > std::abs(worst))
            worst = imbalance;
    }
    long double power = 0;
    for (const auto& src : g.sources)
        power += scale * src.watts;
    a.cell_W = double(worst);
    a.global_W = double(std::accumulate(external.begin(), external.end(), 0.L) - power);
    for (int i = 0; i < 4; ++i)
        a.sides_W[i] = double(external[i]);
    a.native_converged = s.native_converged;
    auto bnorm = norm(s.rhs_W);
    if (s.zero_rhs) {
        a.native_converged =
            a.native_converged && !s.native_relative && s.iterations == 0 &&
            std::fpclassify(bnorm) == FP_ZERO && std::fpclassify(norm(s.rise_K)) == FP_ZERO &&
            std::fpclassify(norm(s.compensated_W)) == FP_ZERO &&
            std::fpclassify(norm(s.ordinary_W)) == FP_ZERO &&
            std::fpclassify(norm(independent)) == FP_ZERO && std::fpclassify(power) == FP_ZERO;
    } else {
        a.original_relative = norm(s.compensated_W) / bnorm;
        s.ordinary_relative = norm(s.ordinary_W) / bnorm;
        s.replay_relative = norm(independent) / bnorm;
        a.native_converged = a.native_converged && s.native_relative && *s.native_relative >= 0 &&
                             *s.native_relative <= 3e-10 && s.iterations > 0;
    }
    s.gates = assess(a);
    if (s.zero_rhs)
        s.gates.residual = a.native_converged ? "ZERO_RHS" : "FAIL";
    if (!s.native_audit || (!s.zero_rhs && !strict_residual(s.replay_relative)))
        s.gates.overall = "FAIL";
}
} // namespace

// Higham section 3. Use the independently reconstructed matrix for both
// norms. The zero probe has an exact-zero rule and no conditioning penalty.
Field probe_rho(const Row& row) {
    Field rho;
    for (const auto& x : row.applied_to) {
        long double numerator = 0, denominator = 0;
        for (std::size_t c = 0; c < row.cells; ++c) {
            long double absolute = 0, product = 0;
            for (const auto& f : faces(row, c)) {
                const long double neighbor = f.exterior ? 0 : x[f.neighbor];
                absolute += f.geometry * (std::abs(x[c]) + std::abs(neighbor));
                product += f.geometry * (x[c] - neighbor);
            }
            numerator = std::hypot(numerator, absolute);
            denominator = std::hypot(denominator, product);
        }
        rho.push_back(denominator > 0 ? double(numerator / denominator)
                                      : (numerator > 0 ? absent : 0.));
    }
    return rho;
}

void replay(Row& row, const RunPlanV1& plan) {
    auto start = Clock::now();
    const auto n = row.cells;
    Field observed, expected;
    row.replay_ax.clear();
    const auto connections = 3 * n + n / (row.actual.axes_m[0].size() - 1) +
                             n / (row.actual.axes_m[1].size() - 1) +
                             n / (row.actual.axes_m[2].size() - 1);
    observed.reserve(connections);
    expected.reserve(connections);
    const double ambient = row.actual.ambient_K - row.actual.bottom_K;
    std::vector<Field> ax(plan.probes.size(), Field(n));
    std::vector<Field> original(row.solutions.size(), Field(n)),
        flux(row.solutions.size(), Field(6 * n));
    for (auto& s : row.solutions) {
        s.temperature_K.assign(n, row.actual.reference_K);
        s.ordinary_W.resize(n);
        s.compensated_W.resize(n);
    }
    for (std::size_t c = 0; c < n; ++c) {
        auto star = faces(row, c);
        for (auto& f : star) {
            if (f.exterior || c < f.neighbor) {
                observed.push_back(f.stored);
                expected.push_back(f.geometry);
            }
            for (std::size_t i = 0; i < ax.size(); ++i) {
                auto& x = plan.probes[i];
                ax[i][c] += f.geometry * (x[c] - (f.exterior ? 0 : x[f.neighbor]));
            }
        }
        for (std::size_t i = 0; i < original.size(); ++i)
            residual(star,
                     c,
                     row.solutions[i],
                     row.mode == "sparse",
                     original[i],
                     flux[i],
                     ambient * plan.power_scales[i]);
    }
    row.replay_conductance = difference(expected, observed, "W/K");
    for (std::size_t i = 0; i < ax.size(); ++i)
        row.replay_ax.push_back(difference(ax[i], row.ax_W[i], "W"));
    for (std::size_t i = 0; i < original.size(); ++i)
        audit(row.solutions[i], original[i], flux[i], row.actual, plan.power_scales[i]);
    row.measured.audit_s += elapsed(start);
}
} // namespace chipcae::screen_compare::v1
