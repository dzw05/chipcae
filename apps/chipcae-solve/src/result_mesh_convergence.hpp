#pragma once

#include "chipcae/adapt/stop.hpp"

#include <filesystem>

namespace chipcae::adapt {
// Internal compile scaffold: the existing Result<T> cannot instantiate optional<void>.
template <>
struct Result<void> {
    bool succeeded{};
    std::string error;
    explicit operator bool() const { return succeeded; }
};
} // namespace chipcae::adapt

namespace chipcae::solve {
struct MeshConvergenceQoiBlock {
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

chipcae::adapt::Result<void>
upsert_mesh_convergence_result_json(const std::filesystem::path& result_json,
                                    const MeshConvergenceReport& report);
} // namespace chipcae::solve
