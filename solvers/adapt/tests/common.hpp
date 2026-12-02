#pragma once
#include "chipcae/adapt/stop.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace test {
inline constexpr double kDoerflerTheta = 1.0;
inline constexpr double kHeatTolerance = 0.01;
inline constexpr double kWarpageTolerance = 0.02;
inline constexpr double kTractionTolerance = 0.05;
// Suggested, pending final I_eff confirmation (ruling section 4).
inline constexpr double kEqLower = 1.0, kEqUpper = 3.0;
inline constexpr double kDwrLower = 0.5, kDwrUpper = 2.0;
inline constexpr double kRoundoff = 1e-9;
inline constexpr double kTrendRoundoff = 1e-7;
inline constexpr double kEquilibriumTolerance = 1e-10;
inline constexpr double kTheoreticalOrder = 2.0, kOrderNeighborhood = 0.5;
inline constexpr double kRootTolerance = 1e-10, kMaximumOrder = 16.0;
inline constexpr std::size_t kCellBudget = 4096, kUnknownBudget = 20000;
inline constexpr std::uint64_t kRssLimitMiB = 15360;
inline void require(bool yes, const char* message) {
    if (!yes)
        throw std::runtime_error(message);
}
inline void close(double got, double want, const char* message) {
    require(std::isfinite(got) && std::abs(got - want) <= kRoundoff * (1.0 + std::abs(want)),
            message);
}
inline chipcae::adapt::GciPolicy gci_policy() {
    return {kTheoreticalOrder, kOrderNeighborhood, kRootTolerance, kMaximumOrder};
}
inline chipcae::adapt::EffectivityPolicy effectivity_policy() {
    return {kEqLower, kEqUpper, kDwrLower, kDwrUpper, kTrendRoundoff, std::nullopt, std::nullopt};
}
inline chipcae::adapt::CharacteristicInput characteristic() {
    return {1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
}
} // namespace test
