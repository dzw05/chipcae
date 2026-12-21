#include "backend_v1.hpp"
#include "core_build.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <set>
#include <stdexcept>

namespace chipcae::screen_compare::v1 {
namespace {
bool bits(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}
bool same_input(const ComparisonInputV1& a, const ComparisonInputV1& b) {
    auto equal = [](auto& x, auto& y) { return same(x, y); };
    return std::ranges::equal(a.axes_m, b.axes_m, equal) &&
           std::ranges::equal(a.k_W_mK, b.k_W_mK, equal) && bits(a.bottom_K, b.bottom_K) &&
           bits(a.ambient_K, b.ambient_K) && bits(a.reference_K, b.reference_K) &&
           bits(a.h_W_m2K, b.h_W_m2K) &&
           std::ranges::equal(a.sources, b.sources, [](const Source& x, const Source& y) {
               return same(x.lo_m, y.lo_m) && same(x.hi_m, y.hi_m) && bits(x.watts, y.watts);
           });
}
bool settings(const Measurements& a, const Measurements& b) {
    return a.pc == b.pc && a.transfer == b.transfer && a.max_iterations == b.max_iterations &&
           bits(a.tolerance, b.tolerance) && a.hierarchy == b.hierarchy &&
           a.hardware == b.hardware && a.backend == b.backend && a.compiler == b.compiler &&
           a.threads == b.threads && a.precision == b.precision &&
           a.solver_revision == b.solver_revision;
}
bool measured(const Row& row) {
    const auto& m = row.measured;
    if (m.precision != "binary64" || m.threads != 2 || m.pc.empty() || m.hardware.empty() ||
        m.compiler.empty() || m.backend.empty() || m.transfer.empty() || m.hierarchy.empty() ||
        m.solver_revision != core_revision || m.max_iterations != 120 ||
        !bits(m.tolerance, 3e-10) || !m.process || !m.peak_rss_bytes ||
        !m.exchange_bytes.value_or(0) || !m.operator_bytes || m.applies != row.ax_W.size() ||
        m.solves != row.solutions.size() || m.pc_builds != m.solves ||
        m.preparations != (row.scenario == "reassemble" ? m.solves : 1) ||
        m.sparse_builds != (row.mode == "sparse" ? m.solves : 0) ||
        (m.sparse_builds && !(m.sparse_build_s > 0 && m.sparse_build_s <= m.solve_s)))
        return false;
    for (double t : {m.setup_s, m.pc_s, m.apply_s, m.solve_s, m.audit_s, m.wall_s})
        if (!(t > 0 && std::isfinite(t) && t <= m.wall_s))
            return false;
    return m.pc_s <= m.solve_s;
}
bool bound(const Row& row, const RunPlanV1& plan, const Row& base) {
    auto n = plan.grid.k_W_mK.size();
    auto columns = n / (plan.grid.axes_m[2].size() - 1);
    auto field = [](const Field& a, std::size_t count) {
        return a.size() == count &&
               std::ranges::all_of(a, [](double v) { return std::isfinite(v); });
    };
    auto& g = row.conductance;
    if (!same_input(row.actual, plan.grid) || row.method != plan.method ||
        row.scenario != plan.scenario || row.cells != n || row.ax_W.size() != plan.probes.size() ||
        row.solutions.size() != plan.power_scales.size() ||
        !settings(row.measured, base.measured) ||
        !std::ranges::equal(
            row.applied_to, plan.probes, [](const auto& a, const auto& b) { return same(a, b); }) ||
        !field(g.top, columns) || !field(g.bottom, columns) || !same(g.top, base.conductance.top) ||
        !same(g.bottom, base.conductance.bottom))
        return false;
    for (int i = 0; i < 3; ++i)
        if (!field(g.positive[i], n) || !same(g.positive[i], base.conductance.positive[i]))
            return false;
    for (auto& ax : row.ax_W)
        if (!field(ax, n))
            return false;
    for (std::size_t i = 0; i < row.solutions.size(); ++i) {
        auto& s = row.solutions[i];
        if (!bits(s.power_scale, plan.power_scales[i]) || !s.native_converged || !s.native_audit ||
            !s.failure.empty() || !field(s.source_W, n) || !field(s.rise_K, n) ||
            !field(s.flux_W, 6 * n) || !field(s.rhs_W, n) ||
            !same(s.rhs_W, base.solutions.at(i).rhs_W) ||
            !same(s.source_W, base.solutions.at(i).source_W) || s.iterations < 0 ||
            s.iterations > row.measured.max_iterations)
            return false;
        // With no volumetric sources a scaled boundary rise supplies the RHS.
        const auto nz = n / columns;
        const double rise = plan.grid.ambient_K - plan.grid.bottom_K;
        for (std::size_t c = 0; c < n; ++c) {
            double expected = s.source_W[c];
            if (c % nz == nz - 1 && !std::is_eq(rise <=> 0.))
                expected = s.power_scale * (rise * g.top[c / nz]);
            if (!bits(s.rhs_W[c], expected))
                return false;
        }
    }
    return true;
}
Comparisons deltas(const Row& base, const Row& row) {
    Comparisons result;
    for (std::size_t i = 0; i < row.ax_W.size(); ++i)
        result.ax.push_back(compare_ax(base.ax_W[i], row.ax_W[i]).difference);
    for (std::size_t i = 0; i < row.solutions.size(); ++i) {
        const auto& a = base.solutions[i];
        const auto& b = row.solutions[i];
        result.residual.push_back(difference(a.compensated_W, b.compensated_W, "W"));
        result.temperature.push_back(difference(a.temperature_K, b.temperature_K, "K"));
        result.flux.push_back(difference(a.flux_W, b.flux_W, "W"));
    }
    return result;
}
bool equal_delta(const Delta& x, const Delta& y) {
    return bits(x.max_abs, y.max_abs) && x.unit == y.unit &&
           x.zero_denominator == y.zero_denominator &&
           x.relative_l2.has_value() == y.relative_l2.has_value() &&
           (!x.relative_l2 || bits(*x.relative_l2, *y.relative_l2));
}
// This is a bitwise integrity check on derived observations at replay,
// never a tolerance on differences between operators.
bool intact(const Row& row, const RunPlanV1& plan) {
    auto copy = row;
    replay(copy, plan);
    if (!same(row.rho, copy.rho) || !std::ranges::all_of(row.rho, attainable) ||
        !equal_delta(row.replay_conductance, copy.replay_conductance) ||
        !std::ranges::equal(row.replay_ax, copy.replay_ax, equal_delta))
        return false;
    for (std::size_t i = 0; i < row.solutions.size(); ++i) {
        const auto& a = row.solutions[i];
        const auto& b = copy.solutions[i];
        if (!same(a.ordinary_W, b.ordinary_W) || !same(a.compensated_W, b.compensated_W) ||
            !same(a.temperature_K, b.temperature_K) || a.gates != b.gates ||
            !equal_delta(a.replay_source, b.replay_source) ||
            !equal_delta(a.replay_flux, b.replay_flux) ||
            !equal_delta(a.replay_residual, b.replay_residual) ||
            !bits(a.ordinary_relative, b.ordinary_relative) ||
            !bits(a.replay_relative, b.replay_relative) ||
            !bits(a.audit.original_relative, b.audit.original_relative) ||
            !bits(a.audit.cell_W, b.audit.cell_W) || !bits(a.audit.global_W, b.audit.global_W) ||
            a.audit.native_converged != b.audit.native_converged)
            return false;
        for (std::size_t side = 0; side < 4; ++side)
            if (!a.audit.sides_W[side] || !bits(*a.audit.sides_W[side], *b.audit.sides_W[side]))
                return false;
    }
    return true;
}
} // namespace

std::string review(const RunPlanV1& plan, const ComparisonReportV1& report) try {
    if (!valid(plan) || report.status != "UNVERIFIED" || report.matched.size() != modes.size() ||
        !report.failure.empty() || !report.optimized.empty())
        return "FAIL";
    for (auto& [key, item] : evidence()) {
        auto it = report.evidence.find(key);
        if (it == report.evidence.end() || it->second.status != item.status ||
            it->second.source != item.source || it->second.owner != item.owner ||
            it->second.reason != item.reason || it->second.code_rule != item.code_rule ||
            it->second.contract_rule != item.contract_rule)
            return "FAIL";
    }
    std::set<std::size_t> processes;
    for (std::size_t i = 0; i < modes.size(); ++i) {
        const auto& row = report.matched[i];
        if (row.mode != modes[i] || !measured(row) ||
            !processes.insert(row.measured.process).second ||
            !bound(row, plan, report.matched.front()) || row.replay_ax.size() != row.ax_W.size() ||
            row.replay_conductance.unit != "W/K" || !intact(row, plan))
            return "FAIL";
        for (auto& s : row.solutions) {
            if (s.gates.overall != "UNVERIFIED" || assess(s.audit).overall == "FAIL" ||
                s.ordinary_W.size() != row.cells || s.compensated_W.size() != row.cells ||
                s.temperature_K.size() != row.cells ||
                s.zero_rhs == s.native_relative.has_value() ||
                (!s.zero_rhs &&
                 !(*s.native_relative >= 0 && *s.native_relative <= row.measured.tolerance)))
                return "FAIL";
        }
        // Compare every operator pair with the same bound matrix and probes.
        // A passing Ax gate does not certify the method or any residual gate.
        for (std::size_t j = 0; j < i; ++j)
            for (std::size_t probe = 0; probe < row.ax_W.size(); ++probe)
                if (compare_ax(report.matched[j].ax_W[probe], row.ax_W[probe]).status == "FAIL")
                    return "FAIL";
        if (i) {
            const auto& got = row.versus_sparse;
            auto want = deltas(report.matched.front(), row);
            if (!std::ranges::equal(got.ax, want.ax, equal_delta) ||
                !std::ranges::equal(got.residual, want.residual, equal_delta) ||
                !std::ranges::equal(got.temperature, want.temperature, equal_delta) ||
                !std::ranges::equal(got.flux, want.flux, equal_delta))
                return "FAIL";
        }
    }
    return "UNVERIFIED";
} catch (const std::exception&) {
    return "FAIL";
}

ComparisonReportV1 compare(const RunPlanV1& plan, const std::filesystem::path& scratch) {
    const auto begin = Clock::now();
    ComparisonReportV1 result;
    result.evidence = evidence();
    if (!valid(plan)) {
        result.status = !plan.method.empty() && plan.method != "cc_struct_tpfa/1" ? "UNSUPPORTED"
                                                                                  : "INPUT_INVALID";
        return result;
    }
    result.status = "FAIL";
    try {
        for (auto mode : modes) {
            auto start = Clock::now();
            auto& row = result.matched.emplace_back(isolated(plan, mode, scratch));
            if (!bound(row, plan, result.matched.front()))
                throw std::runtime_error("native solve, audit or matched input failed");
            replay(row, plan);
            if (result.matched.size() > 1)
                row.versus_sparse = deltas(result.matched.front(), row);
            row.measured.wall_s = elapsed(start);
        }
        result.status = "UNVERIFIED";
        result.status = review(plan, result);
        if (result.status == "FAIL")
            result.failure = "gate or evidence failure";
    } catch (const std::exception& ex) {
        result.status = "FAIL";
        result.failure = ex.what();
    }
    result.elapsed_s = elapsed(begin);
    result.peak_rss_bytes = peak_rss();
    return result;
}
} // namespace chipcae::screen_compare::v1
