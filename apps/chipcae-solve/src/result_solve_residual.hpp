#pragma once

#include <filesystem>
#include <optional>
#include <petscksp.h>
#include <string>
#include <string_view>
#include <vector>

namespace chipcae::solve {
struct KspSolveResidual {
    std::string field;
    std::string ksp_type;
    std::string pc_type;
    int iterations{};
    double initial_true_residual{};
    double final_true_residual{};
    std::string converged_reason;
    bool converged{};
};

struct GlobalBalanceResidual {
    double net_heat_flux{};
    double source_power{};
    double heat_imbalance{};
    double net_force[3]{};
};

struct SolveResidualReport {
    std::vector<KspSolveResidual> linear_solves;
    std::optional<GlobalBalanceResidual> balance;
};

struct ResidualStatus {
    std::string error;
    KspSolveResidual record{};
};

// Call immediately after a solve whose initial guess was zero, retaining its KSP
// configuration. This post-solve interface has no copy of an arbitrary x0:
// nonzero/Knoll starts return an unsupported_initial_guess error, with metadata
// and the independently computed final residual retained. Norm correction here
// does not establish which norm governed the preceding solve's convergence.
ResidualStatus record_ksp_true_residual(KSP ksp, Mat A, Vec x, Vec b, std::string_view field);

ResidualStatus fill_net_force_from_residual(Mat A, Vec x, Vec b, double net_force[3]);

ResidualStatus upsert_solve_residuals_result_json(const std::filesystem::path& result_json,
                                                  const SolveResidualReport& report);
} // namespace chipcae::solve
