#include "backend_v1.hpp"
#include "check.hpp"
#include "core_build.hpp"

#include <limits>

int main(int argc, char** argv) {
    using namespace acceptance;
    Suite suite;
    if (argc != 2)
        return 2;
    const std::string group = argv[1];
    if (group == "reject") {
        validation(suite);
        suite.test("empty dimensions and workload", [] {
            auto p = two_cells();
            p.grid.axes_m[2].clear();
            require(compare(p).status == "INPUT_INVALID", "empty axis");
            p = two_cells();
            p.power_scales.clear();
            require(compare(p).status == "INPUT_INVALID", "empty RHS list");
            p = two_cells();
            p.scenario = "Cold";
            require(compare(p).status == "INPUT_INVALID", "scenario case");
            require(compare_ax({}, {}).status == "FAIL", "empty Ax");
            require(compare_ax({0}, {std::numeric_limits<double>::denorm_min()}).status == "FAIL",
                    "subnormal perturbation");
            require(strict_residual(1e-12) && !strict_residual(std::nextafter(1e-12, INFINITY)) &&
                        !strict_residual(NAN),
                    "independent threshold");
            require(!attainable(650) && attainable(640), "gamma7 bound");
        });
        suite.test("identical products can still be ill-conditioned", [] {
            auto p = two_cells();
            p.grid.axes_m = {Field{0, 1, 2}, Field{0, 1}, Field{0, 1}};
            p.grid.k_W_mK.assign(2, Triple{4096, 1, 1});
            p.grid.sources.clear();
            p.probes = {{1, 1}};
            const auto report = compare(p);
            require(report.matched.size() == 3 && report.status == "FAIL", "high rho accepted");
            for (const auto& row : report.matched) {
                require(compare_ax({3, 3}, row.ax_W.at(0)).status == "PASS" &&
                            row.solutions.at(0).gates.residual == "ZERO_RHS" &&
                            probe_rho(row).at(0) > 650,
                        "wrong cause of rejection");
            }
        });
        suite.test("substitution and rhs changes", [] {
            const auto p = two_cells();
            const auto good = compare(p);
            require(review(p, good) == "UNVERIFIED", "missing control");
            for (int i = 0; i < 4; ++i) {
                auto changed = good;
                auto& r = changed.matched.at(1);
                if (i == 0)
                    r.mode = "sparse";
                if (i == 1)
                    r.solutions.at(0).rhs_W.at(0) += 1.;
                if (i == 2)
                    r.measured.solver_revision = "foreign";
                if (i == 3)
                    r.conductance.positive[2].at(0) += 1.;
                require(review(p, changed) == "FAIL", "substitution accepted");
            }
        });
        oracle_test(suite); // Includes coherent Ax corruption and exact threshold counterexamples.
        for (const double value :
             {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            suite.test("nonfinite Ax rejected", [=] {
                require(subject::compare_ax({1, 0}, {1, value}).status == "FAIL",
                        "nonfinite Ax accepted");
            });
        }
    } else if (group == "binding" || group == "ax") {
        suite.test("two materials in series", [] {
            auto p = two_cells();
            p.grid.k_W_mK.at(1) = {2, 2, 2};
            p.grid.sources.clear();
            p.grid.ambient_K = 303;
            p.grid.h_W_m2K = 0x1p90;
            p.probes = {uniform_probe(2)};
            const auto report = compare(p);
            require(report.status == "UNVERIFIED" && report.matched.size() == 3, "series solve");
            constexpr double conductance = 1. / (1. / 1 + 1. / 2);
            for (const auto& row : report.matched) {
                const auto& s = row.solutions.at(0);
                require(std::abs(row.conductance.positive[2][0] - 2 * conductance) <= 1e-12 &&
                            std::abs(s.flux_W.at(5) + 3 * conductance) <= 1e-12 &&
                            std::abs(s.temperature_K.at(0) - 301) <= 1e-12 &&
                            std::abs(s.temperature_K.at(1) - 302.5) <= 1e-12,
                        "series resistance");
            }
        });
        suite.test("reproducible probe and solve", [] {
            auto p = two_cells();
            p.probes = {uniform_probe(2)};
            const auto first = compare(p);
            p.probes = {uniform_probe(2)};
            const auto second = compare(p);
            for (std::size_t i = 0; i < 3; ++i) {
                const auto& a = first.matched.at(i);
                const auto& b = second.matched.at(i);
                require(a.applied_to == b.applied_to && a.ax_W == b.ax_W &&
                            same(a.solutions.at(0).rise_K, b.solutions.at(0).rise_K),
                        "nonrepeatable output");
            }
        });
        suite.test(group, [&] {
            const auto plan = two_cells();
            const auto report = subject::compare(plan);
            require(report.matched.size() == 3, "missing actual operator branches");
            for (const auto& row : report.matched) {
                require(row.measured.solver_revision !=
                                "92e746865b3e2c20deb7103811c7f833940211ad" &&
                            !row.measured.solver_revision.empty(),
                        "still bound to pinned N1 prototype instead of main core");
                require(row.measured.solver_revision == core_revision, "stale core build");
                require(row.measured.applies > 0, "operator branch not executed");
                require(row.applied_to == plan.probes, "actual probe changed");
                require(row.method == plan.method, "discretization changed");
                for (const auto& solution : row.solutions)
                    require(std::isfinite(solution.replay_relative) &&
                                solution.replay_relative <= 1e-12,
                            "independent true residual exceeds 1e-12");
            }
            for (std::size_t a = 0; a < 3; ++a)
                for (std::size_t b = a + 1; b < 3; ++b)
                    for (std::size_t v = 0; v < plan.probes.size(); ++v)
                        require(subject::compare_ax(report.matched[a].ax_W.at(v),
                                                    report.matched[b].ax_W.at(v))
                                        .status == "PASS",
                                "pairwise Ax exceeds inclusive 1e-12 gate");
            auto changed = report;
            changed.matched.at(1).solutions.at(0).rise_K.at(0) += 1;
            require(subject::review(plan, changed) == "FAIL", "solution perturbation accepted");
        });
    } else {
        return 2;
    }
    std::cout << suite.runs << " assertions groups, " << suite.failures << " failures\n";
    return suite.runs > 0 && suite.failures == 0 ? 0 : 1;
}
