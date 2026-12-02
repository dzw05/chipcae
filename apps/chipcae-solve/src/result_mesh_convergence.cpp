#include "result_mesh_convergence.hpp"

namespace chipcae::solve {
// TEST-FIRST scaffolds only. No calculation, validation, or persistence is implemented.
chipcae::adapt::Result<MeshConvergenceReport>
mesh_convergence_from_history(const chipcae::adapt::StopInput&) {
    return {std::nullopt, "mesh convergence report not implemented"};
}

chipcae::adapt::Result<void> upsert_mesh_convergence_result_json(const std::filesystem::path&,
                                                                 const MeshConvergenceReport&) {
    return {false, "mesh convergence JSON upsert not implemented"};
}
} // namespace chipcae::solve
