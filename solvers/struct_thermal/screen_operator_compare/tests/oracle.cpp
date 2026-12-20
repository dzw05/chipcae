#include "../src/backend_v1.hpp"
#include "check.hpp"
#include "vectors.hpp"

#include <numeric>

namespace acceptance {
namespace {
void field(const Field& x, std::size_t n) {
    require(x.size() == n && n > 0, "missing or truncated field");
    require(std::ranges::all_of(x, [](double v) { return std::isfinite(v); }), "nonfinite field");
}

double norm(const Field& x) {
    double result = 0;
    for (const auto v : x)
        result = std::hypot(result, v);
    return result;
}

// Keep physical differences for review. The assertions below check the evidence
// (including preservation of the unrounded maximum), never its distance to zero.
void record(std::string_view name,
            std::string_view unit,
            const Field& baseline,
            const Field& observed,
            const Delta* reported = nullptr) {
    field(baseline, observed.size());
    field(observed, baseline.size());
    double maximum = 0, distance = 0;
    for (std::size_t i = 0; i < baseline.size(); ++i) {
        const double diff = std::abs(observed[i] - baseline[i]);
        maximum = std::max(maximum, diff);
        distance = std::hypot(distance, diff);
    }
    const double denominator = norm(baseline);
    const bool zero = std::fpclassify(denominator) == FP_ZERO;
    require(std::isfinite(distance) && std::isfinite(denominator), "nonfinite difference norm");
    std::cout << name << " max_abs_" << unit << '=' << maximum << " relative_l2=";
    if (zero)
        std::cout << "zero_denominator";
    else
        std::cout << distance / denominator;
    std::cout << " UNVERIFIED\n";
    if (reported) {
        require(reported->unit == unit && same_bits(reported->max_abs, maximum),
                "wrong recorded maximum or unit");
        require(reported->zero_denominator == zero && reported->relative_l2.has_value() != zero,
                "missing ratio or fabricated denominator");
        if (!zero) {
            const double ratio = *reported->relative_l2;
            require(std::isfinite(ratio) && ratio >= 0 && (ratio > 0) == (distance > 0),
                    "invalid recorded relative norm");
        }
    }
}

struct Replay {
    Field ax, flux, source, residual;
};

// Reconstruct one CV at a time directly from physical geometry. Visit each
// internal face from BOTH incident cells, even when their powers almost cancel.
Replay replay(const Problem& grid, const Field& x, double scale) {
    const auto n = grid.k_W_mK.size();
    field(x, n);
    const auto& axes = grid.axes_m;
    const auto nx = axes[0].size() - 1, ny = axes[1].size() - 1, nz = axes[2].size() - 1;
    require(nx * ny * nz == n, "reference geometry and conductivity shapes differ");
    const std::array stride{nz, nx * nz, std::size_t{1}};
    Replay result{Field(n), Field(6 * n), Field(n), Field(n)};
    for (std::size_t c = 0; c < n; ++c) {
        const std::array index{c / nz % nx, c / nz / nx, c % nz};
        Triple width{};
        for (std::size_t d = 0; d < 3; ++d)
            width[d] = axes[d][index[d] + 1] - axes[d][index[d]];
        for (const auto& source : grid.sources) {
            double power = scale * source.watts;
            for (std::size_t d = 0; d < 3; ++d) {
                const auto lo = std::max(source.lo_m[d], axes[d][index[d]]);
                const auto hi = std::min(source.hi_m[d], axes[d][index[d] + 1]);
                power *= std::max(0., hi - lo) / (source.hi_m[d] - source.lo_m[d]);
            }
            result.source[c] += power;
        }
        // These fixtures have reference=ambient=bottom, so boundary RHS is zero.
        long double residual = result.source[c];
        for (std::size_t side = 0; side < 6; ++side) {
            const std::size_t d = side / 2;
            const bool positive = side % 2 != 0;
            const double area = width[(d + 1) % 3] * width[(d + 2) % 3];
            const double g = 2 * area * grid.k_W_mK[c][d] / width[d];
            const bool exterior = positive ? index[d] + 2 == axes[d].size() : index[d] == 0;
            double other = 0, conductance = g, face = 0;
            if (!exterior) {
                const auto neighbor = positive ? c + stride[d] : c - stride[d];
                const auto pos = positive ? index[d] + 1 : index[d] - 1;
                const double g2 =
                    2 * area * grid.k_W_mK[neighbor][d] / (axes[d][pos + 1] - axes[d][pos]);
                other = x[neighbor];
                conductance = 1 / (1 / g + 1 / g2);
                face = (g * x[c] + g2 * other) / (g + g2);
            } else if (side == 5) {
                const double film = grid.h_W_m2K * area;
                conductance = 1 / (1 / g + 1 / film);
                face = g * x[c] / (g + film);
            } else if (side < 4) {
                continue; // adiabatic
            }
            result.ax[c] += conductance * (x[c] - other);
            residual -=
                static_cast<long double>(conductance) * (static_cast<long double>(x[c]) - other);
            result.flux[6 * c + side] = g * (x[c] - face);
        }
        result.residual[c] = static_cast<double>(residual);
    }
    return result;
}

void balances(const Problem& grid, const Solve& s, double scale) {
    const auto nx = grid.axes_m[0].size() - 1, ny = grid.axes_m[1].size() - 1,
               nz = grid.axes_m[2].size() - 1;
    std::array<long double, 6> boundary{};
    long double worst = 0;
    for (std::size_t c = 0; c < s.source_W.size(); ++c) {
        const auto i = c / nz % nx, j = c / nz / nx, k = c % nz;
        const std::array external{i == 0, i + 1 == nx, j == 0, j + 1 == ny, k == 0, k + 1 == nz};
        long double imbalance = -s.source_W[c];
        for (std::size_t d = 0; d < 6; ++d) {
            const double out = s.flux_W[6 * c + d];
            imbalance += out;
            if (external[d])
                boundary[d] += out;
        }
        worst = std::max(worst, std::abs(imbalance));
    }
    long double global = std::accumulate(boundary.begin(), boundary.end(), 0.L);
    for (const auto& source : grid.sources)
        global -= scale * source.watts;
    std::cout << "max_cell_W=" << worst << " global_W=" << global << '\n';
    require(worst < 1e-8 && s.gates.cell == "PASS", "known cell balance violation");
    require(std::abs(global) < 1e-9 && s.gates.global == "PASS", "known package balance violation");
    for (std::size_t d = 0; d < 4; ++d)
        require(std::abs(boundary[d]) < 1e-9 && s.gates.sides[d] == "PASS",
                "known adiabatic violation");
}

void check_solve(const Problem& grid, const Solve& s, double scale, int limit) {
    const auto n = grid.k_W_mK.size();
    for (const auto* v :
         {&s.source_W, &s.rhs_W, &s.rise_K, &s.temperature_K, &s.ordinary_W, &s.compensated_W})
        field(*v, n);
    field(s.flux_W, 6 * n);
    const auto ref = replay(grid, s.rise_K, scale);
    record("source", "W", ref.source, s.source_W);
    record("rhs", "W", ref.source, s.rhs_W);
    record("flux", "W", ref.flux, s.flux_W);
    record("original row (ordinary)", "W", ref.residual, s.ordinary_W);
    record("original row (compensated)", "W", ref.residual, s.compensated_W);
    Field temperature(n);
    for (std::size_t c = 0; c < n; ++c) {
        temperature[c] = s.rise_K[c] + grid.reference_K;
        require((ref.source[c] > 0) == (s.source_W[c] > 0) && s.source_W[c] >= 0,
                "wrong source support");
    }
    record("absolute temperature", "K", temperature, s.temperature_K);
    require(std::ranges::equal(s.rhs_W, s.source_W, same_bits),
            "nonzero boundary RHS at reference");
    const double bnorm = norm(s.rhs_W);
    require(!s.zero_rhs && bnorm > 0 && s.native_relative.has_value(),
            "missing nonzero RHS result");
    const double original = norm(s.compensated_W) / bnorm;
    std::cout << "iterations=" << s.iterations << " native=" << *s.native_relative
              << " ordinary=" << norm(s.ordinary_W) / bnorm << " compensated=" << original
              << " independent=" << norm(ref.residual) / norm(ref.source) << '\n';
    require(s.native_converged && s.iterations > 0 && s.iterations <= limit &&
                s.gates.native == "PASS",
            "native solve failure");
    require(*s.native_relative >= 0 && *s.native_relative <= 3e-10 && original <= 3e-10 &&
                s.gates.residual == "PASS",
            "known original residual violation");
    balances(grid, s, scale);
    require(s.gates.overall == "UNVERIFIED", "unsigned original checks cannot be passed");
}
} // namespace

void check_physics(const Plan& plan, const Row& row) {
    for (std::size_t i = 0; i < plan.probes.size(); ++i) {
        const auto ref = replay(plan.grid, plan.probes[i], 1.);
        record("independent Ax", "W", ref.ax, row.ax_W.at(i));
    }
    for (std::size_t i = 0; i < plan.power_scales.size(); ++i)
        check_solve(
            plan.grid, row.solutions.at(i), plan.power_scales[i], row.measured.max_iterations);
}

void check_comparisons(const Row& sparse, const Row& other) {
    const auto& delta = other.versus_sparse;
    const auto n = sparse.solutions.size();
    require(delta.ax.size() == sparse.ax_W.size() && delta.residual.size() == n &&
                delta.temperature.size() == n && delta.flux.size() == n,
            "incomplete comparison evidence");
    for (std::size_t i = 0; i < sparse.ax_W.size(); ++i)
        record("matched Ax", "W", sparse.ax_W[i], other.ax_W.at(i), &delta.ax[i]);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& a = sparse.solutions[i];
        const auto& b = other.solutions.at(i);
        require(std::ranges::equal(a.source_W, b.source_W, same_bits) &&
                    std::ranges::equal(a.rhs_W, b.rhs_W, same_bits),
                "different loads");
        record(
            "matched original residual", "W", a.compensated_W, b.compensated_W, &delta.residual[i]);
        record("matched temperature", "K", a.temperature_K, b.temperature_K, &delta.temperature[i]);
        record("matched flux", "W", a.flux_W, b.flux_W, &delta.flux[i]);
    }
}

Plan two_cells() {
    Problem grid{{Field{0, 1}, Field{0, 1}, Field{0, 1, 2}},
                 {{1, 1, 1}, {1, 1, 1}},
                 {{{0, 0, 0}, {1, 1, 1}, 1}, {{0, 0, 1}, {1, 1, 2}, 3}},
                 300,
                 300,
                 300,
                 2};
    Plan plan{grid, {}, {1}, "cold"};
    for (const auto& item : fixtures::products)
        plan.probes.emplace_back(item.x.begin(), item.x.end());
    return plan;
}

void oracle_test(Suite& suite) {
    auto plan = two_cells();
    suite.test("two-cell reference fixture", [&] {
        // Check the independent test calculator against hand-derived, exactly
        // representable inputs before it is used to record physical differences.
        for (std::size_t i = 0; i < std::size(fixtures::products); ++i) {
            const auto ref = replay(plan.grid, plan.probes[i], 1.);
            require(std::ranges::equal(ref.ax, fixtures::products[i].ax_W, same_bits),
                    "inconsistent two-cell reference fixture");
        }
    });
    const auto report = subject::compare(plan);
    for (const auto mode : modes) {
        suite.test(std::string("two-cell oracle ") + mode, [&] {
            const auto it = std::ranges::find(report.matched, mode, &Row::mode);
            require(it != report.matched.end(), "missing two-cell result");
            require(it->ax_W.size() == std::size(fixtures::products), "incomplete oracle products");
            for (std::size_t i = 0; i < std::size(fixtures::products); ++i) {
                const auto& expected = fixtures::products[i].ax_W;
                record("analytic Ax", "W", Field(expected.begin(), expected.end()), it->ax_W[i]);
            }
            const auto& s = it->solutions.at(0);
            record("analytic T", "K", {301, 302}, s.temperature_K);
            record("analytic flux", "W", {0, 0, 0, 0, 2, -1, 0, 0, 0, 0, 1, 2}, s.flux_W);
            check_physics(plan, *it);
        });
    }
    suite.test("consistent Ax violation fails report review", [&] {
        require(subject::review(plan, report) == "UNVERIFIED", "missing intact control");
        auto changed = report;
        auto& row = changed.matched.at(1);
        for (auto& value : row.ax_W.at(0))
            value *= 1.5;
        // Refresh every derived Ax observation: failure must come from the
        // threshold, not a stale evidence integrity check or a residual gate.
        const auto before = row.measured.audit_s;
        subject::replay(row, plan);
        row.measured.wall_s += row.measured.audit_s - before;
        row.versus_sparse.ax.at(0) =
            subject::compare_ax(changed.matched.front().ax_W.at(0), row.ax_W.at(0)).difference;
        require(subject::review(plan, changed) == "FAIL", "consistent Ax violation accepted");
    });
    suite.test("operator difference 0.5 fails hard gate", [] {
        // Exact nonphysical norm example: 2.5 / hypot(3,4) = 0.5.
        const auto got = subject::compare_ax({3, 4}, {3, 6.5});
        require(!got.diagnostic_only && same_bits(got.criterion, 1e-12) && got.status == "FAIL",
                "operator violation must fail");
        require(got.applicability.status == "UNVERIFIED" && got.applicability.owner == "Zhiwei" &&
                    !got.applicability.reason.empty() && !got.applicability.source.empty(),
                "missing independent signoff evidence");
        require(got.difference.relative_l2 && same_bits(*got.difference.relative_l2, 0.5),
                "wrong relative two-norm");
    });
    suite.test("operator equality at 1e-12 passes", [] {
        // Norm(reference)=1 and norm(delta)=1e-12, with no subtraction rounding:
        // the changed coordinate starts at zero. Expected ratio is analytic.
        const auto got = subject::compare_ax({1, 0}, {1, 1e-12});
        require(got.status == "PASS" && got.difference.relative_l2 &&
                    same_bits(*got.difference.relative_l2, 1e-12),
                "inclusive Ax boundary");
    });
    suite.test("operator one ULP above 1e-12 fails", [] {
        const auto upper = std::nextafter(1e-12, INFINITY);
        const auto got = subject::compare_ax({1, 0}, {1, upper});
        require(got.status == "FAIL" && got.difference.relative_l2 &&
                    same_bits(*got.difference.relative_l2, upper),
                "strict Ax violation");
    });
    for (bool equal : {true, false}) {
        suite.test(equal ? "zero denominator identical passes" : "zero denominator differs fails",
                   [=] {
                       const auto got = subject::compare_ax({0, 0}, {equal ? 0. : 1., 0});
                       require(got.difference.zero_denominator && !got.difference.relative_l2 &&
                                   !got.diagnostic_only && got.status == (equal ? "PASS" : "FAIL"),
                               "zero denominator requires exact absolute agreement");
                   });
    }
    suite.test("zero RHS branch preserves geometry", [&] {
        auto zero = plan;
        zero.grid.sources.clear();
        const auto result = subject::compare(zero);
        require(result.matched.size() == 3, "zero RHS branch missing");
        for (const auto& row : result.matched) {
            const auto& s = row.solutions.at(0);
            require(row.cells == 2 && s.zero_rhs && s.native_converged && !s.native_relative,
                    "zero branch missing or fabricated ratio");
            for (const auto* v : {&s.rhs_W, &s.rise_K, &s.ordinary_W, &s.compensated_W}) {
                field(*v, 2);
                require(std::fpclassify(norm(*v)) == FP_ZERO, "nonzero value on zero RHS branch");
            }
        }
    });
    suite.test("squared norm underflow is not zero RHS", [&] {
        auto tiny = plan;
        tiny.grid.sources.resize(1);
        tiny.grid.sources.front().watts = 1e-200;
        require(subject::compare(tiny).status == "FAIL", "underflow masqueraded as zero RHS");
    });
}
} // namespace acceptance
