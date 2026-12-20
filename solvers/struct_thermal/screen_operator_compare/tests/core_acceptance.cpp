#include "check.hpp"

#include <limits>

int main(int argc, char** argv) {
    using namespace acceptance;
    Suite suite;
    if (argc != 2)
        return 2;
    const std::string group = argv[1];
    if (group == "reject") {
        validation(suite);
        oracle_test(suite); // Includes coherent Ax corruption and exact threshold counterexamples.
        for (const double value :
             {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            suite.test("nonfinite Ax rejected", [=] {
                require(subject::compare_ax({1, 0}, {1, value}).status == "FAIL",
                        "nonfinite Ax accepted");
            });
        }
    } else if (group == "binding" || group == "ax") {
        suite.test(group, [&] {
            const auto plan = two_cells();
            const auto report = subject::compare(plan);
            require(report.matched.size() == 3, "missing actual operator branches");
            for (const auto& row : report.matched) {
                require(row.measured.solver_revision !=
                                "92e746865b3e2c20deb7103811c7f833940211ad" &&
                            !row.measured.solver_revision.empty(),
                        "still bound to pinned N1 prototype instead of main core");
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
