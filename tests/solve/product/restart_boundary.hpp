#pragma once
#include "restart_proof.hpp"

#include <petscksp.h>

namespace restart_boundary {
using fvm_test::require;
namespace pf = chipcae::solvers::fem::product;

struct Diagnostics {
    int budget = -1, restarts = -1, iterations = -1;
    std::vector<int> used;
    std::vector<double> ratios;
};
inline Diagnostics diagnostics(const std::string& text, const pf::Result& result, int budget) {
    Diagnostics d;
    std::istringstream lines(text);
    std::string line;
    int sum = 0;
    while (std::getline(lines, line)) {
        std::istringstream fields(line);
        std::string prefix, token;
        fields >> prefix >> token;
        if (token.starts_with("segment=")) {
            const int index = std::stoi(token.substr(8));
            require(index == static_cast<int>(d.used.size()), "ordered segment diagnostics");
            fields >> token;
            require(token.starts_with("used="), "segment iteration field");
            const int used = std::stoi(token.substr(5));
            require(used >= 0, "nonnegative segment work");
            d.used.push_back(used);
            sum += used;
            fields >> token;
            require(token.starts_with("true_ratio="), "segment true residual field");
            const double ratio = std::stod(token.substr(11));
            require(std::isfinite(ratio), "finite diagnostic true residual");
            d.ratios.push_back(ratio);
        } else if (token.starts_with("budget=")) {
            d.budget = std::stoi(token.substr(7));
            fields >> token;
            require(token.starts_with("restarts="), "restart count field");
            d.restarts = std::stoi(token.substr(9));
            fields >> token;
            require(token.starts_with("iterations="), "total iteration field");
            d.iterations = std::stoi(token.substr(11));
        }
    }
    require(d.budget == budget && d.restarts >= 0 && d.restarts <= budget,
            "reported restart budget and count");
    require(static_cast<int>(d.used.size()) == d.restarts + 1 && d.used.front() > 0,
            "positive first segment and one diagnostic per segment");
    require(sum == d.iterations && sum == result.iterations, "all segment contributions counted");
    return d;
}
struct FreezeRestart {
    FreezeRestart() {
        PetscBool exists{};
        require(PetscOptionsHasName(nullptr, nullptr, "-chipcae_test_freeze_restart", &exists) ==
                        0 &&
                    !exists,
                "restart fault option initially absent");
        require(PetscOptionsSetValue(nullptr, "-chipcae_test_freeze_restart", nullptr) == 0,
                "enable test-only restart restriction");
    }
    ~FreezeRestart() { PetscOptionsClearValue(nullptr, "-chipcae_test_freeze_restart"); }
};
inline void paired(const chipcae::solvers::fvm::FvGrid& grid,
                   const chipcae::solvers::fvm::ThermalResult& heat,
                   const pf::Problem& problem) {
    const double rtol = problem.rtol.value_or(1e-11);
    int first_used = -1;
    auto run = [&](int budget, bool restricted) {
        std::ostringstream text;
        auto result = fvm_test::take(
            pf::internal::solve_with_restart_budget(grid, heat, problem, budget, &text),
            "copper boundary real product solve");
        // Keep the unrestricted control diagnostics separate from the BOUNDARY record
        // consumed by vem_boundary_gate.py (which reads stdout).
        auto& out = restricted ? std::cout : std::cerr;
        out << "PREMISE_BEGIN system=copper-44 budget=" << budget << " restricted=" << restricted
            << '\n'
            << text.str();
        const auto d = diagnostics(text.str(), result, budget);
        const double ratio = result.residual_norm / result.rhs_norm;
        out << std::setprecision(17) << "PREMISE budget=" << budget << " restricted=" << restricted
            << " reason=" << result.reason << " ratio=" << ratio << " rtol=" << rtol << '\n';
        require(result.reason > 0 && result.pc_used == "gamg", "positive reason and default PC");
        require(std::isfinite(ratio) && result.rhs_norm > 0, "finite nonzero RHS true ratio");
        require(d.ratios.front() > rtol, "same real system first segment misses true tolerance");
        if (budget == 0)
            first_used = d.used.front();
        else
            require(d.used.front() == first_used, "same measured first segment across controls");
        if (restricted) {
            require(d.restarts == budget && budget > 0, "positive restart budget exhausted");
            require(d.used.back() == 0, "test-only zero-work restart restriction applied");
            require(d.ratios.back() > rtol && ratio > rtol,
                    "exhausted restart retains unmet true tolerance");
            require(ratio > 1e-12 && ratio <= 1e-7, "unchanged V&V and R5 between-gates premise");
            std::cout << std::setprecision(17) << "BOUNDARY {\"reason\":" << result.reason
                      << ",\"rhs_norm\":" << result.rhs_norm
                      << ",\"iterations\":" << result.iterations
                      << ",\"residual_norm\":" << result.residual_norm
                      << ",\"pc_requested\":\"gamg\",\"pc_used\":\"" << result.pc_used << "\"}\n";
        } else if (budget == 0) {
            require(d.restarts == 0 && ratio > rtol, "budget zero is red at true tolerance");
            if (std::getenv("CHIPCAE_RESTART_PROOF_EXPECT_RED"))
                require(ratio <= rtol, "RED: returned true residual <= rtol_eff");
        } else {
            require(d.restarts == 1 && ratio <= rtol && d.ratios.back() <= rtol,
                    "budget one unrestricted control is green at true tolerance");
        }
    };
    run(0, false);
    run(1, false);
    const auto public_result =
        fvm_test::take(pf::solve(grid, heat, problem), "public copper solve");
    require(public_result.reason > 0 && public_result.pc_used == "gamg" &&
                public_result.residual_norm / public_result.rhs_norm <= rtol,
            "same fixture passes unchanged public pf::solve path");
    const FreezeRestart restriction;
    run(1, true);
}
} // namespace restart_boundary
