#pragma once
// S4b neighbor-die selection, per the architect-signed definition
// (handoff/chain2-s4b-contract-1229/arch-sign-neighbor/neighbor-die-definition.md).
// Pure geometry on the B (candidate) assembly only; no temperatures, no mesh adjacency.
#include <array>
#include <optional>
#include <string>
#include <vector>
namespace chipcae::desktop::screen_compare_v1 {
struct AssemblyBody {
    std::string bodyId;                 // assembly body_id
    std::string type;                   // "die", "tim", "lid", "substrate", ... ; empty = unlabeled
    std::optional<std::array<double, 3>> lo, hi; // raw box bounds from the assembly file, metres
};
struct NeighborBasis {
    std::string status;                 // ok | not-in-die | single-die | unavailable
    std::string neighbor;               // die_id, empty unless status == ok
    std::optional<double> gapM;         // set only when status == ok
    std::vector<std::string> ties;      // other die_ids at exactly the same gap
    std::optional<std::string> reason;  // set when status == unavailable
};
inline constexpr const char* kNeighborRule = "min-euclid-gap/B-assembly";
// bAssembly: the B assembly only. peakBody: body_id owning the c_B cell (nullopt = unreadable).
NeighborBasis selectNeighborDie(const std::vector<AssemblyBody>& bAssembly,
                                const std::optional<std::string>& peakBody);
} // namespace chipcae::desktop::screen_compare_v1
