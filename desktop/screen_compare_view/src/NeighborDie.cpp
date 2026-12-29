#include "NeighborDie.hpp"

#include <algorithm>
#include <cmath>
#include <set>
namespace chipcae::desktop::screen_compare_v1 {
namespace {
NeighborBasis unavailable(std::string why) {
    return {"unavailable", {}, std::nullopt, {}, std::move(why)};
}
bool validBox(const AssemblyBody& b) {
    if (!b.lo || !b.hi)
        return false;
    for (int k = 0; k < 3; ++k)
        if (!std::isfinite((*b.lo)[k]) || !std::isfinite((*b.hi)[k]) || (*b.lo)[k] > (*b.hi)[k])
            return false;
    return true;
}
// Squared minimum Euclidean distance between two closed axis-aligned boxes.
// Evaluated in long double with no tolerance; touching faces give exactly 0.
long double gap2(const AssemblyBody& a, const AssemblyBody& b) {
    long double s = 0;
    for (int k = 0; k < 3; ++k) {
        long double d = 0;
        if ((*b.lo)[k] > (*a.hi)[k])
            d = static_cast<long double>((*b.lo)[k]) - (*a.hi)[k];
        else if ((*a.lo)[k] > (*b.hi)[k])
            d = static_cast<long double>((*a.lo)[k]) - (*b.hi)[k];
        s += d * d;
    }
    return s;
}
} // namespace
NeighborBasis selectNeighborDie(const std::vector<AssemblyBody>& bAssembly,
                                const std::optional<std::string>& peakBody) {
    if (!peakBody || peakBody->empty())
        return unavailable("c_B body ownership unreadable");
    std::set<std::string> seen;
    const AssemblyBody* home = nullptr;
    for (const auto& b : bAssembly) {
        if (b.bodyId.empty() || !seen.insert(b.bodyId).second)
            return unavailable("duplicate or missing body_id");
        if (b.type.empty())
            return unavailable("body type label missing: " + b.bodyId);
        if (b.bodyId == *peakBody)
            home = &b;
    }
    if (!home)
        return unavailable("c_B body not in B assembly: " + *peakBody);
    if (home->type != "die")
        return {"not-in-die", {}, std::nullopt, {}, std::nullopt};
    std::vector<const AssemblyBody*> dies;
    for (const auto& b : bAssembly)
        if (b.type == "die" && &b != home)
            dies.push_back(&b);
    if (dies.empty())
        return {"single-die", {}, std::nullopt, {}, std::nullopt};
    if (!validBox(*home))
        return unavailable("geometry missing or invalid: " + home->bodyId);
    for (auto* d : dies)
        if (!validBox(*d))
            return unavailable("geometry missing or invalid: " + d->bodyId);
    long double best = gap2(*home, *dies.front());
    for (auto* d : dies)
        best = std::min(best, gap2(*home, *d));
    std::vector<std::string> at;
    for (auto* d : dies)
        if (gap2(*home, *d) == best)
            at.push_back(d->bodyId);
    std::sort(at.begin(), at.end()); // std::string compares by byte value
    NeighborBasis r{"ok", at.front(), static_cast<double>(std::sqrt(best)), {}, std::nullopt};
    r.ties.assign(at.begin() + 1, at.end());
    return r;
}
} // namespace chipcae::desktop::screen_compare_v1
