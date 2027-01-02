#include "NeighborDie.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
namespace chipcae::desktop::screen_compare_v1 {
namespace {
// Exact arithmetic on binary64 values (architect clarification r2-exact, SUMS 53b90f19):
// every finite double is an integer mantissa times 2^e, so after aligning all inputs to
// the smallest exponent the gaps, squares and sums are plain integers. A tiny unsigned
// big integer (32-bit limbs, little-endian) is enough; no floating point decides order.
struct Big {
    std::vector<std::uint32_t> d; // magnitude, no trailing zero limbs
    void trim() {
        while (!d.empty() && d.back() == 0)
            d.pop_back();
    }
};
int cmp(const Big& a, const Big& b) {
    if (a.d.size() != b.d.size())
        return a.d.size() < b.d.size() ? -1 : 1;
    for (std::size_t i = a.d.size(); i-- > 0;)
        if (a.d[i] != b.d[i])
            return a.d[i] < b.d[i] ? -1 : 1;
    return 0;
}
Big add(const Big& a, const Big& b) {
    Big r;
    r.d.resize(std::max(a.d.size(), b.d.size()) + 1, 0);
    std::uint64_t carry = 0;
    for (std::size_t i = 0; i < r.d.size(); ++i) {
        std::uint64_t s = carry;
        if (i < a.d.size())
            s += a.d[i];
        if (i < b.d.size())
            s += b.d[i];
        r.d[i] = static_cast<std::uint32_t>(s);
        carry = s >> 32;
    }
    r.trim();
    return r;
}
Big sub(const Big& a, const Big& b) { // requires a >= b
    Big r;
    r.d.resize(a.d.size(), 0);
    std::int64_t borrow = 0;
    for (std::size_t i = 0; i < a.d.size(); ++i) {
        std::int64_t s = static_cast<std::int64_t>(a.d[i]) - borrow -
                         (i < b.d.size() ? static_cast<std::int64_t>(b.d[i]) : 0);
        borrow = s < 0 ? 1 : 0;
        if (s < 0)
            s += std::int64_t{1} << 32;
        r.d[i] = static_cast<std::uint32_t>(s);
    }
    r.trim();
    return r;
}
Big mul(const Big& a, const Big& b) {
    Big r;
    if (a.d.empty() || b.d.empty())
        return r;
    r.d.assign(a.d.size() + b.d.size(), 0);
    for (std::size_t i = 0; i < a.d.size(); ++i) {
        std::uint64_t carry = 0;
        for (std::size_t j = 0; j < b.d.size(); ++j) {
            std::uint64_t t = static_cast<std::uint64_t>(a.d[i]) * b.d[j] + r.d[i + j] + carry;
            r.d[i + j] = static_cast<std::uint32_t>(t);
            carry = t >> 32;
        }
        std::size_t k = i + b.d.size();
        while (carry) {
            std::uint64_t t = static_cast<std::uint64_t>(r.d[k]) + carry;
            r.d[k++] = static_cast<std::uint32_t>(t);
            carry = t >> 32;
        }
    }
    r.trim();
    return r;
}
Big shl(std::uint64_t m, int shift) { // m * 2^shift, shift >= 0
    Big r;
    if (m == 0)
        return r;
    r.d.assign(static_cast<std::size_t>(shift / 32) + 3, 0);
    const int bit = shift % 32;
    const std::size_t at = static_cast<std::size_t>(shift / 32);
    if (bit == 0) {
        r.d[at] = static_cast<std::uint32_t>(m);
        r.d[at + 1] = static_cast<std::uint32_t>(m >> 32);
    } else { // m < 2^53, so m << bit fits in three limbs
        r.d[at] = static_cast<std::uint32_t>(m << bit);
        r.d[at + 1] = static_cast<std::uint32_t>(m >> (32 - bit));
        r.d[at + 2] = static_cast<std::uint32_t>(m >> (64 - bit));
    }
    r.trim();
    return r;
}
// Finite double x == sign * mant * 2^exp exactly (mant < 2^53). Zero (either sign) -> mant 0.
void split(double x, std::uint64_t& mant, int& exp) {
    if (x == 0) {
        mant = 0;
        exp = INT_MAX;
        return;
    }
    int e = 0;
    const double f = std::frexp(std::fabs(x), &e);        // |x| = f * 2^e, f in [0.5, 1)
    mant = static_cast<std::uint64_t>(std::ldexp(f, 53)); // exact: f has <= 53 significant bits
    exp = e - 53;
    while (mant && (mant & 1u) == 0) {
        mant >>= 1;
        ++exp;
    }
}
// Exact gap along one axis, scaled by 2^-base: max(0, lo_b - hi_a, lo_a - hi_b).
Big axisGap(double loA, double hiA, double loB, double hiB, int base) {
    double hi, lo; // gap = hi - lo with hi > lo, or no gap (closed boxes overlap/touch)
    if (loB > hiA) {
        hi = loB;
        lo = hiA;
    } else if (loA > hiB) {
        hi = loA;
        lo = hiB;
    } else {
        return {};
    }
    std::uint64_t mh, ml;
    int eh, el;
    split(hi, mh, eh);
    split(lo, ml, el);
    const Big bh = shl(mh, mh ? eh - base : 0), bl = shl(ml, ml ? el - base : 0);
    // hi > lo. Signs: both >= 0 -> bh - bl; hi >= 0 > lo -> bh + bl; both < 0 -> bl - bh.
    if (lo >= 0)
        return sub(bh, bl);
    if (hi >= 0)
        return add(bh, bl);
    return sub(bl, bh);
}
// Display only: scaling avoids intermediate overflow. The final result can
// exceed the finite double range. Never used for ordering or ties.
double displayGap(const Big& b, int base) {
    if (b.d.empty())
        return 0.0;
    const int top = static_cast<int>(b.d.size()) - 1;
    double v = 0; // b / 2^(32*top), in [1, 2^32)
    for (int i = top; i >= 0 && i >= top - 2; --i)
        v += std::ldexp(static_cast<double>(b.d[static_cast<std::size_t>(i)]), 32 * (i - top));
    int e = 32 * top + 2 * base;
    if (e % 2 != 0) {
        v *= 2;
        --e;
    }
    return std::ldexp(std::sqrt(v), e / 2);
}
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
    // Include the finite binary64 limit (2^53 - 1) * 2^971 in the common scale.
    std::uint64_t maxMant;
    int maxExp;
    split(std::numeric_limits<double>::max(), maxMant, maxExp);
    int base = maxExp;
    auto note = [&](double x) {
        std::uint64_t m;
        int e;
        split(x, m, e);
        if (m)
            base = std::min(base, e);
    };
    for (auto* b : {home})
        for (int k = 0; k < 3; ++k) {
            note((*b->lo)[k]);
            note((*b->hi)[k]);
        }
    for (auto* b : dies)
        for (int k = 0; k < 3; ++k) {
            note((*b->lo)[k]);
            note((*b->hi)[k]);
        }
    std::vector<Big> sq;
    for (auto* d : dies) {
        Big s;
        for (int k = 0; k < 3; ++k) {
            const Big g = axisGap((*home->lo)[k], (*home->hi)[k], (*d->lo)[k], (*d->hi)[k], base);
            s = add(s, mul(g, g));
        }
        sq.push_back(std::move(s));
    }
    std::size_t best = 0;
    for (std::size_t i = 1; i < dies.size(); ++i)
        if (cmp(sq[i], sq[best]) < 0)
            best = i;
    // A gap above the limit can still round to a finite display value.
    const Big limit = shl(maxMant, maxExp - base);
    if (cmp(sq[best], mul(limit, limit)) > 0)
        return unavailable("selected die gap exceeds the finite double range");
    std::vector<std::string> at;
    for (std::size_t i = 0; i < dies.size(); ++i)
        if (cmp(sq[i], sq[best]) == 0)
            at.push_back(dies[i]->bodyId);
    std::sort(at.begin(), at.end()); // std::string compares by unsigned byte value
    const double gap = displayGap(sq[best], base);
    if (!std::isfinite(gap))
        return unavailable("selected die gap exceeds the finite double range");
    NeighborBasis r{"ok", at.front(), gap, {}, std::nullopt};
    r.ties.assign(at.begin() + 1, at.end());
    return r;
}
} // namespace chipcae::desktop::screen_compare_v1
