#pragma once

#include "chipcae/adapt/stop.hpp"

#include <filesystem>

namespace chipcae::solve {
struct MeshConvergenceQoiBlock {
    // Coarse to fine; short histories are left aligned with zero padding.
    // Raw nonfinite Q is retained in memory and serialized as JSON null.
    double q[chipcae::adapt::kStopWindowLevels]{};
    std::uint64_t counts[chipcae::adapt::kStopWindowLevels]{};
    std::optional<double> observed_order;
    std::optional<double> gci_fine;
    std::optional<double> eta;
    std::optional<double> rho;
    bool oscillatory{};
    bool passed{};
};

struct MeshConvergenceReport {
    bool stop_verdict{};
    bool terminal_failure{};
    std::string reason;
    MeshConvergenceQoiBlock doors[chipcae::adapt::kQoiCount]{};
};

chipcae::adapt::Result<MeshConvergenceReport>
mesh_convergence_from_history(const chipcae::adapt::StopInput& input);

// Terminal reports retain raw window data but clear all derived fields/flags.
// New documents use the brief's frozen synthetic metadata, including
// case_id=mesh_convergence_synthetic, date=19700101, commit=0000000.
// Existing metadata is preserved; synthetic defaults are never applied to it.
struct UpsertResult {
    bool succeeded{};
    std::string error;
    explicit operator bool() const { return succeeded; }
};
UpsertResult upsert_mesh_convergence_result_json(const std::filesystem::path& result_json,
                                                 const MeshConvergenceReport& report);
} // namespace chipcae::solve
