#include "cases.hpp"
#include "check.hpp"

#include <set>
#include <utility>

namespace acceptance {
namespace {
Plan workload(const std::array<Field, 3>& axes, std::string scenario) {
    const auto nx = axes[0].size() - 1, ny = axes[1].size() - 1, nz = axes[2].size() - 1;
    const auto count = nx * ny * nz;
    Problem grid{axes, {}, {}, 308.15, 308.15, 308.15, 5000};
    // Layer jump, two die replacements and one off-grid spot. Source powers
    // are already split into background and spot to avoid loading either twice.
    for (std::size_t j = 0; j < ny; ++j)
        for (std::size_t i = 0; i < nx; ++i)
            for (std::size_t k = 0; k < nz; ++k) {
                const Triple top = j < ny / 2 ? Triple{45, 45, 45} : Triple{32, 16, 8};
                grid.k_W_mK.push_back(k < nz / 2 ? Triple{12, 12, 12} : top);
            }
    const auto x = axes[0][nx / 2], y = axes[1][ny / 2], z = axes[2][nz / 2];
    grid.sources = {{{0, 0, z}, {x, y, axes[2].back()}, 0.05},
                    {{21e-6, 33e-6, z}, {61e-6, 73e-6, axes[2].back()}, 0.03},
                    {{x, 0, z}, {axes[0].back(), y, axes[2].back()}, 0.}};
    Field basis(count), constant(count, 1.), alternating(count), cancellation(count, 1.);
    basis[(nx + 2) * nz + 1] = 1.;
    for (std::size_t c = 0; c < count; ++c) {
        alternating[c] = (c % 2) ? -1. : 1.;
        if (c % 3 == 1)
            cancellation[c] = std::nextafter(1., 2.);
    }
    // Only the RHS changes in the reuse case. Reassembly repeats the same problem.
    Field scales{1.};
    if (scenario == "multi_rhs")
        scales.push_back(0.5);
    if (scenario == "reassemble")
        scales.push_back(1.);
    return {
        std::move(grid), {basis, constant, alternating, cancellation}, scales, std::move(scenario)};
}

const Row& find_row(const Report& report, std::string_view mode) {
    const auto it = std::ranges::find(report.matched, mode, &Row::mode);
    require(it != report.matched.end(), "no matched operator row");
    require(std::ranges::count(report.matched, mode, &Row::mode) == 1, "duplicate matched row");
    return *it;
}

void check_binding(const Plan& plan, const Row& row) {
    require(row.method == plan.method && row.scenario == plan.scenario,
            "method or scenario substitution");
    const auto& a = row.actual;
    const auto& b = plan.grid;
    require(row.cells == b.k_W_mK.size(), "wrong cell count");
    const auto same = [](const auto& x, const auto& y) {
        return std::ranges::equal(x, y, same_bits);
    };
    require(std::ranges::equal(a.axes_m, b.axes_m, same) &&
                std::ranges::equal(a.k_W_mK, b.k_W_mK, same),
            "axes or conductivity changed");
    require(same_bits(a.bottom_K, b.bottom_K) && same_bits(a.ambient_K, b.ambient_K) &&
                same_bits(a.reference_K, b.reference_K) && same_bits(a.h_W_m2K, b.h_W_m2K),
            "boundary conditions changed");
    require(std::ranges::equal(a.sources,
                               b.sources,
                               [&](const Source& s, const Source& t) {
                                   return same(s.lo_m, t.lo_m) && same(s.hi_m, t.hi_m) &&
                                          same_bits(s.watts, t.watts);
                               }),
            "power or support changed");
    require(std::ranges::equal(row.applied_to, plan.probes, same),
            "different or omitted Ax probes");
    require(row.ax_W.size() == plan.probes.size() &&
                row.solutions.size() == plan.power_scales.size(),
            "incomplete apply or solve coverage");
}

void timings(const Plan& plan, const Row& row, std::set<std::size_t>& cold_processes) {
    const auto& m = row.measured;
    require(!m.hardware.empty() && !m.compiler.empty() && !m.backend.empty() &&
                !m.solver_revision.empty(),
            "missing machine, build or backend identity");
    require(m.threads == 2 && m.precision == "binary64", "execution configuration changed");
    require(!m.pc.empty() && !m.transfer.empty() && m.max_iterations > 0 && m.tolerance > 0 &&
                std::isfinite(m.tolerance),
            "missing effective solver settings");
    require(m.applies >= plan.probes.size() && m.solves == plan.power_scales.size(),
            "apply or solve branch not executed");
    require(m.preparations == (plan.scenario == "reassemble" ? m.solves : 1),
            "incorrect operator reuse");
    require(m.pc_builds == m.solves, "prototype PC setup must be counted on each solve");
    if (plan.scenario == "cold")
        require(m.process != 0 && cold_processes.insert(m.process).second, "cold process reused");
    for (const auto seconds : {m.setup_s, m.pc_s, m.apply_s, m.solve_s, m.audit_s, m.wall_s})
        require(std::isfinite(seconds) && seconds > 0 && seconds <= m.wall_s,
                "missing, invalid or inconsistent stage wall time");
    require(m.peak_rss_bytes > 0 && m.exchange_bytes.has_value(),
            "missing memory or transfer cost");
    std::cout << row.cells << ' ' << row.mode << ' ' << row.scenario << ' ' << m.hardware << ' '
              << m.compiler << ' ' << m.backend << ' ' << m.precision << " threads=" << m.threads
              << " pc=" << m.pc << " pc_builds=" << m.pc_builds << " hierarchy=" << m.hierarchy
              << " transfer=" << m.transfer << " max_iterations=" << m.max_iterations
              << " tolerance=" << m.tolerance << " revision=" << m.solver_revision
              << " pid=" << m.process << " preparations=" << m.preparations
              << " applies=" << m.applies << " solves=" << m.solves
              << " sparse_builds=" << m.sparse_builds << " sparse_build_s=" << m.sparse_build_s
              << " operator_bytes=" << m.operator_bytes << " setup_s=" << m.setup_s
              << " pc_s=" << m.pc_s << " apply_s=" << m.apply_s << " solve_s=" << m.solve_s
              << " audit_s=" << m.audit_s << " wall_s=" << m.wall_s
              << " peak_rss_bytes=" << m.peak_rss_bytes << " exchange_bytes=" << *m.exchange_bytes
              << '\n';
}

void same_settings(const Measurements& a, const Measurements& b) {
    require(a.pc == b.pc && a.transfer == b.transfer && a.threads == b.threads &&
                a.precision == b.precision && a.max_iterations == b.max_iterations &&
                same_bits(a.tolerance, b.tolerance) && a.backend == b.backend &&
                a.hardware == b.hardware && a.solver_revision == b.solver_revision &&
                a.compiler == b.compiler,
            "effective PC, backend or solve configuration differs");
}

void evidence(const Report& report) {
    require(report.status == "UNVERIFIED", "unsigned synthetic results cannot certify a method");
    for (const auto key : {"operator_relative",
                           "device_relative",
                           "original_relative",
                           "checker_lock",
                           "real_board"}) {
        const auto& item = report.evidence.at(key);
        require(item.status == "UNVERIFIED" && !item.reason.empty() && !item.source.empty() &&
                    !item.owner.empty(),
                "incomplete missing-evidence record");
    }
    // screen-checks-struct, draft indices 0..3 versus checker-lock §2.
    for (const auto side : {"xmin", "xmax", "ymin", "ymax"}) {
        const auto& item = report.evidence.at(std::string("adiabatic_abs/") + side);
        require(item.status == "CONFLICT" && item.code_rule == "<=1e-12 W" &&
                    item.contract_rule == "<1e-9 W" && !item.source.empty() &&
                    !item.reason.empty() && item.owner == "Zhiwei",
                "lost code or contract evidence");
    }
    for (const auto mode : modes) {
        if (std::ranges::find(report.optimized, mode, &Row::mode) == report.optimized.end()) {
            const auto& missing = report.evidence.at(std::string("optimized/") + mode);
            require(missing.status == "UNVERIFIED" && !missing.reason.empty() &&
                        !missing.source.empty() && !missing.owner.empty(),
                    "silent optimized PC omission");
        }
    }
}

void mutations(Suite& suite, const Plan& plan, const Report& good) {
    const auto reject = [&](const char* name, auto mutate) {
        suite.test(name, [&] {
            require(subject::review(plan, good) == "UNVERIFIED", "missing intact replay control");
            auto damaged = good;
            mutate(damaged.matched.at(0));
            require(subject::review(plan, damaged) == "FAIL", "damaged evidence accepted");
        });
    };
    reject("changed source", [](Row& r) { r.solutions.at(0).source_W.at(0) += 1.; });
    reject("changed coefficient", [](Row& r) { r.actual.k_W_mK.at(0)[2] *= 2.; });
    reject("changed boundary", [](Row& r) { r.actual.h_W_m2K *= 2.; });
    reject("swapped index order", [](Row& r) {
        auto& x = r.applied_to.at(0);
        // Swap the basis element with its location in the prototype order.
        const auto& axes = r.actual.axes_m;
        const auto ny = axes[1].size() - 1, nz = axes[2].size() - 1;
        const auto nx = axes[0].size() - 1;
        std::swap(x.at((nx + 2) * nz + 1), x.at((2 * ny + 1) * nz + 1));
    });
    suite.test("changed requested power scale", [&] {
        auto stale = plan;
        stale.power_scales.at(0) = 0.5;
        require(subject::review(stale, good) == "FAIL", "stale load accepted");
    });
    reject("changed ordinary residual", [](Row& r) { r.solutions.at(0).ordinary_W.at(0) += 1.; });
    reject("changed rise", [](Row& r) { r.solutions.at(0).rise_K.at(0) += 1.; });
    reject("changed side verdict", [](Row& r) { r.solutions.at(0).gates.sides.at(1) = "FAIL"; });
    reject("changed conductance", [](Row& r) { r.conductance.positive[0].at(0) *= 2; });
    reject("changed PC", [](Row& r) { r.measured.pc += ".other"; });
    reject("missing measurement", [](Row& r) { r.measured.exchange_bytes.reset(); });
    reject("unexecuted apply", [](Row& r) { r.measured.applies = 0; });
    reject("unexecuted solve", [](Row& r) { r.measured.solves = 0; });
}
} // namespace

void scenarios_test(Suite& suite) {
    constexpr std::array<std::size_t, 3> sizes{5000, 50000, 100000};
    static_assert(std::size(fixtures::grids) == sizes.size());
    std::set<std::size_t> processes;
    int checked = 0;
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        for (const auto scenario : scenarios) {
            const auto plan = workload(fixtures::grids[i], scenario);
            const auto name = std::to_string(sizes[i]) + " " + scenario;
            const auto report = subject::compare(plan);
            std::cout << "group cells=" << sizes[i] << " scenario=" << scenario
                      << " status=" << report.status << " total_s=" << report.elapsed_s
                      << " parent_peak_rss_bytes=" << report.peak_rss_bytes
                      << " failure=" << report.failure << '\n';
            for (const auto mode : modes) {
                suite.test(name + " " + mode, [&] {
                    require(plan.grid.k_W_mK.size() == sizes[i], "incorrect fixture shape");
                    const auto& row = find_row(report, mode);
                    check_binding(plan, row);
                    timings(plan, row, processes);
                    check_physics(plan, row);
                    ++checked;
                });
            }
            suite.test(name + " matched differences", [&] {
                require(report.matched.size() == 3, "expected exactly three matched operators");
                const auto& baseline = find_row(report, "sparse");
                check_binding(plan, baseline);
                for (const auto mode : {"stencil", "matrix_free"}) {
                    const auto& row = find_row(report, mode);
                    check_binding(plan, row);
                    same_settings(baseline.measured, row.measured);
                    check_comparisons(baseline, row);
                }
                require(report.elapsed_s > 0 && report.peak_rss_bytes > 0,
                        "missing total measurement");
                evidence(report);
                require(subject::review(plan, report) == "UNVERIFIED",
                        "unexpected synthetic verdict");
            });
            if (i == 0 && plan.scenario == "cold")
                mutations(suite, plan, report);
        }
    }
    suite.test("coverage", [&] {
        require(checked == 27, "expected 3 sizes x 3 scenarios x 3 executed modes");
    });
}
} // namespace acceptance
