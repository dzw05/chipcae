#pragma once
#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "fvm_test_util.hpp"

#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace chipcae::solvers::fem::product::internal {
mesh::Expected<Result> solve_with_restart_budget(
    const fvm::FvGrid&, const fvm::ThermalResult&, const Problem&, int, std::ostream*);
}
namespace restart_proof {
inline chipcae::solvers::fem::product::Result
paired(const chipcae::solvers::fvm::FvGrid& grid,
       const chipcae::solvers::fvm::ThermalResult& heat,
       const chipcae::solvers::fem::product::Problem& problem,
       const char* name) {
    namespace pf = chipcae::solvers::fem::product;
    using fvm_test::require;
    const double rtol = problem.rtol.value_or(1e-11);
    int first_used = -1;
    std::optional<pf::Result> positive;
    for (int budget : {0, 3}) {
        std::ostringstream diag;
        const auto result = fvm_test::take(
            pf::internal::solve_with_restart_budget(grid, heat, problem, budget, &diag),
            "paired real product solve");
        std::cout << "PROOF_BEGIN system=" << name << " budget=" << budget << '\n' << diag.str();
        std::istringstream lines(diag.str());
        std::string line;
        int segments = 0, sum = 0, restarts = -1, total = -1, reported_budget = -1;
        double first_ratio = 0;
        while (std::getline(lines, line)) {
            if (line.starts_with("RESTART_DIAG segment=")) {
                std::istringstream fields(line.substr(21));
                int index{}, used{};
                double ratio{};
                std::string used_key, ratio_key;
                // Read key=value tokens without depending on machine iteration counts.
                std::string token;
                fields >> index >> token;
                require(token.starts_with("used="), "segment used field");
                used = std::stoi(token.substr(5));
                fields >> token;
                require(token.starts_with("true_ratio="), "segment true ratio field");
                ratio = std::stod(token.substr(11));
                require(index == segments && used > 0, "ordered positive segment contributions");
                if (segments == 0) {
                    first_ratio = ratio;
                    if (budget == 0)
                        first_used = used;
                    else
                        require(used == first_used, "same system same first segment");
                }
                ++segments;
                sum += used;
            } else if (line.starts_with("RESTART_DIAG budget=")) {
                std::istringstream fields(line.substr(20));
                std::string token;
                fields >> reported_budget >> token;
                require(token.starts_with("restarts="), "restart count field");
                restarts = std::stoi(token.substr(9));
                fields >> token;
                require(token.starts_with("iterations="), "total iteration field");
                total = std::stoi(token.substr(11));
            }
        }
        const double ratio = result.residual_norm / result.rhs_norm;
        std::cout << std::setprecision(17) << "PROOF system=" << name << " budget=" << budget
                  << " first=" << first_used << " restarts=" << restarts << " sum=" << sum
                  << " iterations=" << result.iterations << " reason=" << result.reason
                  << " ratio=" << ratio << " rtol_eff=" << rtol
                  << " budget_exhausted=" << (restarts == budget) << std::endl;
        require(reported_budget == budget && segments == restarts + 1,
                "diagnostic budget and segment count");
        require(sum == total && total == result.iterations, "total equals segment contributions");
        require(result.reason > 0 && first_ratio > rtol, "first segment converged above true rtol");
        if (budget == 0) {
            require(restarts == 0 && ratio > rtol, "disabled continuation cannot meet true rtol");
            // Opt-in expected-red demonstration uses exactly the positive acceptance gate.
            if (std::getenv("CHIPCAE_RESTART_PROOF_EXPECT_RED"))
                require(ratio <= rtol, "RED: returned true residual <= rtol_eff");
        } else {
            require(restarts >= 1 && restarts <= budget, "positive budget actually continued");
            require(std::isfinite(ratio) && ratio <= rtol, "returned true residual <= rtol_eff");
            positive = result;
        }
    }
    return positive.value();
}
} // namespace restart_proof
