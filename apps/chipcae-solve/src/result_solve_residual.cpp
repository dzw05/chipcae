#include "result_solve_residual.hpp"

namespace chipcae::solve {
// Inert link stubs for the test-first acceptance commit. No solver or I/O behavior yet.
ResidualStatus record_ksp_true_residual(KSP, Mat, Vec, Vec, std::string_view) {
    return {"not_implemented", {}};
}

ResidualStatus fill_net_force_from_residual(Mat, Vec, Vec, double[3]) {
    return {"not_implemented", {}};
}

ResidualStatus upsert_solve_residuals_result_json(const std::filesystem::path&,
                                                  const SolveResidualReport&) {
    return {"not_implemented", {}};
}
} // namespace chipcae::solve
