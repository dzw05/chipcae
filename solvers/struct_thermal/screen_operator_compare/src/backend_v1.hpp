#pragma once
#include "screen_compare/compare_v1.hpp"

#include <chrono>
#include <cstdint>
#include <span>

namespace chipcae::screen_compare::v1 {
using Clock = std::chrono::steady_clock;
inline double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

inline constexpr std::uint64_t probe_seed = 1221;
Field uniform_probe(std::size_t cells);
Field probe_rho(const Row&);
bool attainable(long double rho);
bool strict_residual(double relative);

// One CPU worker owns Kokkos and all levels. An RHS is a power multiplier
// applied to the prepared source. The fixed native PC has no tuning knobs.
Row execute(const RunPlanV1&, std::string_view mode);
Row isolated(const RunPlanV1&, std::string_view mode, const std::filesystem::path& scratch);
std::size_t peak_rss();
bool valid(const RunPlanV1&);
void replay(Row&, const RunPlanV1&);
Delta difference(std::span<const double>, std::span<const double>, std::string unit);
std::map<std::string, Evidence> evidence();
std::string_view ax_status(const Delta&);
bool same(std::span<const double>, std::span<const double>);
} // namespace chipcae::screen_compare::v1
