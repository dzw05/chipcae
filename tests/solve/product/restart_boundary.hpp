#pragma once
#include "restart_proof.hpp"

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
            require(used > 0, "positive segment work");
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
// The thin laminate has a rounding floor above true rtol despite positive KSP
// reasons. Exercise the unmodified solver, including real work in the restart.
inline void paired(const chipcae::solvers::fvm::FvGrid& grid,
                   const chipcae::solvers::fvm::ThermalResult& heat,
                   pf::Problem problem) {
    problem.rtol = 1e-13;     // Stricter than the product default 1e-11.
    problem.max_iter = 10000; // Legal problem limit, not an expected iteration count.
    const double rtol = *problem.rtol;
    int first_used = -1;
    for (int budget : {0, 1}) {
        std::ostringstream text;
        auto result = fvm_test::take(
            pf::internal::solve_with_restart_budget(grid, heat, problem, budget, &text),
            "thin copper boundary real product solve");
        // The Python gate reads the budget=1 BOUNDARY and diagnostics on stdout.
        auto& out = budget == 1 ? std::cout : std::cerr;
        out << "PREMISE_BEGIN system=thin-copper-laminate budget=" << budget << '\n' << text.str();
        const auto d = diagnostics(text.str(), result, budget);
        const double ratio = result.residual_norm / result.rhs_norm;
        out << std::setprecision(17) << "PREMISE budget=" << budget << " reason=" << result.reason
            << " ratio=" << ratio << " rtol=" << rtol << " max_iter=" << *problem.max_iter
            << " margin=" << ratio / rtol << '\n';
        require(result.reason > 0 && result.pc_used == "gamg", "positive reason and default PC");
        require(std::isfinite(ratio) && result.rhs_norm > 0, "finite nonzero RHS true ratio");
        require(d.ratios.front() > rtol, "same real system first segment misses true tolerance");
        require(d.restarts == budget, "measured restart budget exhausted");
        require(d.ratios.back() > rtol && ratio > rtol,
                "exhausted restart retains unmet true tolerance");
        // Fail closed if another platform loses the premise's two-decade margin.
        require(d.ratios.front() > 100 * rtol && d.ratios.back() > 100 * rtol && ratio > 100 * rtol,
                "true residual has at least two decades of margin above tolerance");
        require(ratio > 1e-12 && ratio <= 1e-7, "unchanged V&V and R5 between-gates premise");
        require(result.iterations <= *problem.max_iter, "legal total iteration limit");
        if (budget == 0) {
            first_used = d.used.front();
        } else {
            require(d.used.front() == first_used, "same measured first segment across controls");
            require(d.used.back() > 0, "restart performs actual solver iterations");
            std::cout << std::setprecision(17) << "BOUNDARY {\"reason\":" << result.reason
                      << ",\"rhs_norm\":" << result.rhs_norm
                      << ",\"iterations\":" << result.iterations
                      << ",\"residual_norm\":" << result.residual_norm
                      << ",\"pc_requested\":\"gamg\",\"pc_used\":\"" << result.pc_used << "\"}\n";
        }
    }
}
} // namespace restart_boundary
