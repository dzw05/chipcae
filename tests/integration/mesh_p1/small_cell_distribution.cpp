#include "chipcae/mesh/background/column_hierarchy.hpp"
#include "chipcae/mesh/cut/cut_distribution.hpp"
#include "chipcae/mesh/cut/outline_cut.hpp"
#include "chipcae/mesh/cut/plane_cut.hpp"
#include "chipcae/mesh/cut/region_cut.hpp"
#include "support.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
using namespace chipcae::mesh;
using namespace chipcae::mesh::cut;
using chipcae::Index;
using chipcae::Real;
using k1::expect;
using Vec = std::array<long double, 3>;
using Mat = std::array<Vec, 3>;

void check(bool condition, const std::string& message) {
    expect(condition, message.c_str());
}
template <class T>
T value(Expected<T> result, const std::string& message) {
    if (!result)
        check(false, message + " [" + result.error().path + "] " + result.error().reason);
    return std::move(result.value());
}
void near(long double actual,
          long double expected,
          long double relative,
          const std::string& message,
          long double absolute = 0) {
    check(std::isfinite(actual) &&
              std::abs(actual - expected) <= absolute + relative * std::abs(expected),
          message);
}

// Hand-built grids avoid tensor-grid snapping when testing 1e-12 fractions. Coordinates are
// unit parent boxes. GIDs use the public hierarchy helper, including on rectangular grids.
HexMeshArrays grid(unsigned nx, unsigned ny, unsigned nz, int levels = 1) {
    HexMeshArrays m;
    for (unsigned a = 0; a < 3; ++a)
        for (unsigned i = 0; i <= std::array{nx, ny, nz}[a]; ++i)
            m.axes[a].push_back(i);
    m.grid_report.levels = levels;
    m.attr_table.layers = {{"A", 1}, {"B", 2}};
    m.attr_table.materials = {{"solid", 1}, {"barrier", 2}};
    m.attr_table.bodies = {{"body", 1}, {"other", 2}};
    m.attr_table.entries = {{"A", "", 1, 1}, {"B", "", 1, 1}, {"A", "", 2, 1}, {"A", "", 1, 2}};
    constexpr std::array<std::array<unsigned, 3>, 8> corners{
        {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}};
    for (unsigned j = 0; j < ny; ++j)
        for (unsigned i = 0; i < nx; ++i)
            for (unsigned k = 0; k < nz; ++k) {
                for (const auto& p : corners) {
                    m.hex.push_back(static_cast<Local>(m.vertices.size() / 3));
                    m.node_gid.push_back(m.hex.back());
                    m.vertices.insert(m.vertices.end(),
                                      {Real(i + p[0]), Real(j + p[1]), Real(k + p[2])});
                }
                m.attribute.push_back(3); // Barrier material unless explicitly participating.
                const auto L = static_cast<unsigned>(levels - 1);
                m.elem_gid.push_back(
                    static_cast<Index>(dense_index(nx >> L, ny >> L, L, i, j)) * nz + k);
            }
    return m;
}
std::size_t cell(const HexMeshArrays& m, unsigned i, unsigned j, unsigned k = 0) {
    const auto nx = m.axes[0].size() - 1;
    const auto nz = m.axes[2].size() - 1;
    return (j * nx + i) * nz + k;
}
struct Box {
    std::array<Real, 3> lo{0, 0, 0}, hi{1, 1, 1};
    Local attr = 1;
    // -1 means geometric opening. Other values let tests exercise mismatched face data.
    std::array<Real, 6> opening{-1, -1, -1, -1, -1, -1};
};
Box slab(Real t, unsigned axis = 0, bool centered = false) {
    Box b;
    b.lo[axis] = centered ? (1 - t) / 2 : 0;
    b.hi[axis] = b.lo[axis] + t;
    return b;
}
void append(HexMeshArrays& m, CutLayerArrays& c, std::size_t e, const std::vector<Box>& boxes) {
    c.cut_elem.push_back(static_cast<Local>(e));
    c.cut_elem_gid.push_back(m.elem_gid[e]);
    const auto lo = 3 * static_cast<std::size_t>(m.hex[8 * e]);
    const auto hi = 3 * static_cast<std::size_t>(m.hex[8 * e + 6]);
    std::array<Real, 3> h{};
    for (unsigned a = 0; a < 3; ++a)
        h[a] = m.vertices[hi + a] - m.vertices[lo + a];
    for (const auto& b : boxes) {
        std::array<Real, 3> d{};
        for (unsigned a = 0; a < 3; ++a)
            d[a] = b.hi[a] - b.lo[a];
        const Real volume = d[0] * d[1] * d[2];
        c.sub_attribute.push_back(b.attr);
        c.sub_volfrac.push_back(volume);
        // Tensor two-point Gauss integrates every quadratic moment exactly.
        for (unsigned q = 0; q < 8; ++q) {
            for (unsigned a = 0; a < 3; ++a)
                c.vq_xi[a].push_back((b.lo[a] + b.hi[a]) / 2 +
                                     ((q >> a) & 1U ? 1 : -1) * d[a] / std::sqrt(12.0));
            c.vq_w.push_back(volume / 8);
        }
        c.vq_off.push_back(static_cast<Local>(c.vq_w.size()));
        // Multi-subcell test convention: sq_off has one row per subcell, just like vq_off.
        // Production currently emits one subcell per cut row, so both conventions coincide.
        for (unsigned side = 0; side < 6; ++side) {
            const auto a = side / 2;
            const bool touches = side % 2 ? b.hi[a] == 1 : b.lo[a] == 0;
            const Real area =
                b.opening[side] >= 0
                    ? b.opening[side]
                    : (touches ? d[(a + 1) % 3] * h[(a + 1) % 3] * d[(a + 2) % 3] * h[(a + 2) % 3]
                               : 0);
            if (area > 0) {
                c.sq_side.push_back(static_cast<Local>(side));
                c.sq_w.push_back(area);
                for (unsigned axis = 0; axis < 3; ++axis)
                    c.sq_xi[axis].push_back(axis == a ? Real(side % 2) : .5);
            }
        }
        c.sq_off.push_back(static_cast<Local>(c.sq_w.size()));
        c.bq_off.push_back(0);
    }
    c.sub_off.push_back(static_cast<Local>(c.sub_attribute.size()));
}
CutDistribution distribution(const HexMeshArrays& m, const CutLayerArrays& c) {
    return value(cut_distribution(m, c, {m.grid_report.levels - 1}), "distribution must succeed");
}
void invariant(const CutDistribution& d) {
    check(d.bad == std::accumulate(d.target_rank.begin(), d.target_rank.end(), d.no_target),
          "bad == sum(target_rank) + no_target");
    check(d.chain_over_2 <= d.no_target, "chain_over_2 is a subset of no_target");
    check(d.bad == d.tau_below.back(), "bad equals final cumulative tau count");
}
void same(const CutDistribution& a, const CutDistribution& b) {
#define SAME(field) check(a.field == b.field, "exact distribution field: " #field)
    SAME(total_cells);
    SAME(cut_cells);
    SAME(sub_cells);
    SAME(void_cells);
    SAME(theta_below);
    SAME(tau_below);
    SAME(bad);
    SAME(target_rank);
    SAME(no_target);
    SAME(width_deficit);
    SAME(group_over_8);
    SAME(chain_over_2);
    SAME(groups);
    SAME(groups_cross_coarsest);
    SAME(groups_phi_mixed);
    SAME(by_layer);
    SAME(max_bad_per_column);
    SAME(ambiguous_neighbor);
#undef SAME
    check(std::bit_cast<std::uint64_t>(a.max_open_area_mismatch) ==
              std::bit_cast<std::uint64_t>(b.max_open_area_mismatch),
          "max_open_area_mismatch representation (including signed zero)");
}

// The oracle uses long-double moments and a closed-form symmetric cubic eigensolver,
// independently of the production two-pass/Jacobi algorithm. Diagonal matrices are exact.
long double eigen_min(Mat a) {
    const long double off = a[0][1] * a[0][1] + a[0][2] * a[0][2] + a[1][2] * a[1][2];
    if (off == 0)
        return std::min({a[0][0], a[1][1], a[2][2]});
    const long double mean = (a[0][0] + a[1][1] + a[2][2]) / 3;
    long double p2 = 2 * off;
    for (unsigned i = 0; i < 3; ++i)
        p2 += (a[i][i] - mean) * (a[i][i] - mean);
    const long double p = std::sqrt(p2 / 6);
    for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 3; ++j)
            a[i][j] = (a[i][j] - (i == j ? mean : 0)) / p;
    const long double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                            a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                            a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    const long double angle = std::acos(std::clamp(det / 2, -1.0L, 1.0L)) / 3;
    return mean + 2 * p * std::cos(angle + 2 * std::numbers::pi_v<long double> / 3);
}
struct Moments {
    long double volume = 0;
    Vec center{};
    Mat central{};
};
struct CV {
    std::size_t elem = 0, local_sub = 0;
    bool cut = false;
    AttributeRecord attr;
    Vec lo{}, h{};
    Moments moments;
    std::array<Real, 6> opening{};
    Real theta = 1;
    long double tau = 1;
};
long double width(const Moments& m, const Vec& h) {
    Mat scaled{};
    for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 3; ++j)
            scaled[i][j] = m.central[i][j] / (h[i] * h[j]);
    return std::sqrt(std::max(0.0L, 12 * eigen_min(scaled) / m.volume));
}
Moments combine(const std::vector<CV>& cv, const std::vector<std::size_t>& indices) {
    Moments m;
    for (const auto i : indices) {
        m.volume += cv[i].moments.volume;
        for (unsigned a = 0; a < 3; ++a)
            m.center[a] += cv[i].moments.volume * cv[i].moments.center[a];
    }
    for (auto& x : m.center)
        x /= m.volume;
    for (const auto i : indices)
        for (unsigned a = 0; a < 3; ++a)
            for (unsigned b = 0; b < 3; ++b)
                m.central[a][b] += cv[i].moments.central[a][b] +
                                   cv[i].moments.volume * (cv[i].moments.center[a] - m.center[a]) *
                                       (cv[i].moments.center[b] - m.center[b]);
    return m;
}
std::vector<CV> reference_cvs(const HexMeshArrays& m, const CutLayerArrays& c) {
    std::vector<CV> out;
    for (std::size_t e = 0; e < m.attribute.size(); ++e) {
        if (std::find(c.void_elem.begin(), c.void_elem.end(), static_cast<Local>(e)) !=
            c.void_elem.end())
            continue;
        const auto row = std::find(c.cut_elem.begin(), c.cut_elem.end(), static_cast<Local>(e));
        const auto r = static_cast<std::size_t>(row - c.cut_elem.begin());
        const bool cut = row != c.cut_elem.end();
        const auto begin = cut ? static_cast<std::size_t>(c.sub_off[r]) : 0;
        const auto end = cut ? static_cast<std::size_t>(c.sub_off[r + 1]) : 1;
        for (auto s = begin; s < end; ++s) {
            CV cv;
            cv.elem = e;
            cv.local_sub = s - begin;
            cv.cut = cut;
            cv.attr = m.attr_table.entries[static_cast<std::size_t>(
                (cut ? c.sub_attribute[s] : m.attribute[e]) - 1)];
            const auto l = 3 * static_cast<std::size_t>(m.hex[8 * e]);
            const auto u = 3 * static_cast<std::size_t>(m.hex[8 * e + 6]);
            for (unsigned a = 0; a < 3; ++a) {
                cv.lo[a] = m.vertices[l + a];
                cv.h[a] = m.vertices[u + a] - m.vertices[l + a];
            }
            const auto jac = cv.h[0] * cv.h[1] * cv.h[2];
            if (!cut) {
                cv.moments.volume = jac;
                for (unsigned a = 0; a < 3; ++a) {
                    cv.moments.center[a] = cv.lo[a] + cv.h[a] / 2;
                    cv.moments.central[a][a] = jac * cv.h[a] * cv.h[a] / 12;
                    cv.opening[2 * a] = cv.opening[2 * a + 1] = static_cast<Real>(jac / cv.h[a]);
                }
            } else {
                cv.theta = c.sub_volfrac[s];
                for (Local q = c.vq_off[s]; q < c.vq_off[s + 1]; ++q) {
                    const auto p = static_cast<std::size_t>(q);
                    const auto w = static_cast<long double>(c.vq_w[p]) * jac;
                    cv.moments.volume += w;
                    for (unsigned a = 0; a < 3; ++a)
                        cv.moments.center[a] += w * (cv.lo[a] + cv.h[a] * c.vq_xi[a][p]);
                }
                for (auto& x : cv.moments.center)
                    x /= cv.moments.volume;
                for (Local q = c.vq_off[s]; q < c.vq_off[s + 1]; ++q) {
                    const auto p = static_cast<std::size_t>(q);
                    Vec delta{};
                    for (unsigned a = 0; a < 3; ++a)
                        delta[a] = cv.lo[a] + cv.h[a] * c.vq_xi[a][p] - cv.moments.center[a];
                    for (unsigned a = 0; a < 3; ++a)
                        for (unsigned b = 0; b < 3; ++b)
                            cv.moments.central[a][b] += c.vq_w[p] * jac * delta[a] * delta[b];
                }
                cv.tau = width(cv.moments, cv.h);
                for (Local q = c.sq_off[s]; q < c.sq_off[s + 1]; ++q) {
                    const auto p = static_cast<std::size_t>(q);
                    if (c.sq_side[p] >= 0)
                        cv.opening[static_cast<std::size_t>(c.sq_side[p])] += c.sq_w[p];
                }
            }
            out.push_back(cv);
        }
    }
    std::sort(out.begin(), out.end(), [&](const CV& a, const CV& b) {
        return std::pair{m.elem_gid[a.elem], a.local_sub} <
               std::pair{m.elem_gid[b.elem], b.local_sub};
    });
    return out;
}

// O(N²) reference: every CV pair is tested by physical parent bounding boxes. No production
// adjacency, moment, scoring or grouping helper is used. Reverse toggles both bad-cell passes.
CutDistribution reference(const HexMeshArrays& m, const CutLayerArrays& c, bool reverse = false) {
    const auto cv = reference_cvs(m, c);
    const auto n = cv.size();
    const auto none = n;
    const auto nz = static_cast<Index>(m.axes[2].size() - 1);
    CutDistribution d;
    d.total_cells = m.attribute.size();
    d.cut_cells = c.cut_elem.size();
    d.sub_cells = c.sub_volfrac.size();
    d.void_cells = c.void_elem.size();
    std::vector<std::size_t> bad, direct(n, none), target(n, none);
    std::map<Index, std::size_t> bad_column;
    for (std::size_t i = 0; i < n; ++i) {
        if (!cv[i].cut)
            continue;
        ++d.by_layer[cv[i].attr.layer][0];
        for (std::size_t b = 0; b < kThetaBins.size(); ++b)
            d.theta_below[b] += cv[i].theta < kThetaBins[b] ? 1 : 0;
        for (std::size_t b = 0; b < kTauBins.size(); ++b)
            d.tau_below[b] += cv[i].tau < kTauBins[b] ? 1 : 0;
        if (cv[i].tau < kTauStar) {
            bad.push_back(i);
            ++d.bad;
            ++d.by_layer[cv[i].attr.layer][1];
            d.max_bad_per_column =
                std::max(d.max_bad_per_column, ++bad_column[m.elem_gid[cv[i].elem] / nz]);
        }
    }
    struct Candidate {
        std::size_t i;
        Real area;
        long double score;
    };
    std::vector<std::vector<Candidate>> candidates(n);
    for (const auto i : bad) {
        std::array<std::size_t, 6> per_side{};
        for (std::size_t j = 0; j < n; ++j) {
            if (cv[i].elem == cv[j].elem || cv[i].attr.material != cv[j].attr.material ||
                cv[i].attr.body != cv[j].attr.body)
                continue;
            for (unsigned a = 0; a < 3; ++a) {
                bool tangential = true;
                for (unsigned b = 0; b < 3; ++b)
                    if (b != a)
                        tangential &= cv[i].lo[b] == cv[j].lo[b] && cv[i].h[b] == cv[j].h[b];
                if (!tangential)
                    continue;
                int side = -1;
                if (cv[i].lo[a] + cv[i].h[a] == cv[j].lo[a])
                    side = static_cast<int>(2 * a + 1);
                if (cv[j].lo[a] + cv[j].h[a] == cv[i].lo[a])
                    side = static_cast<int>(2 * a);
                if (side < 0)
                    continue;
                const auto s = static_cast<std::size_t>(side);
                const auto x = cv[i].opening[s], y = cv[j].opening[s ^ 1U];
                if (x <= 0 || y <= 0)
                    continue;
                ++per_side[s];
                d.max_open_area_mismatch =
                    std::max(d.max_open_area_mismatch, std::abs(x - y) / std::max(x, y));
                candidates[i].push_back({j, std::min(x, y), width(combine(cv, {i, j}), cv[i].h)});
            }
        }
        for (const auto count : per_side)
            d.ambiguous_neighbor += count > 1 ? 1 : 0;
    }
    if (reverse)
        std::reverse(bad.begin(), bad.end());
    const auto select = [&](std::size_t i, bool chain) -> std::pair<std::size_t, std::size_t> {
        for (std::size_t rank = chain ? 2 : 0; rank < (chain ? 4U : 2U); ++rank) {
            std::vector<Candidate> pool;
            for (const auto& x : candidates[i]) {
                const bool good = cv[x.i].tau >= kTauStar;
                const bool same_layer = cv[x.i].attr.layer == cv[i].attr.layer;
                if ((chain ? (!good && direct[x.i] != none) : good) &&
                    same_layer == (rank % 2 == 0))
                    pool.push_back(x);
            }
            if (pool.empty())
                continue;
            long double best_score = 0;
            for (const auto& x : pool)
                best_score = std::max(best_score, x.score);
            std::erase_if(pool, [&](const auto& x) { return x.score < best_score * (1 - 1e-12L); });
            Real best_area = 0;
            for (const auto& x : pool)
                best_area = std::max(best_area, x.area);
            std::erase_if(pool, [&](const auto& x) { return x.area < best_area * (1 - 1e-12); });
            const auto same_col = [&](const auto& x) {
                return m.elem_gid[cv[x.i].elem] / nz == m.elem_gid[cv[i].elem] / nz;
            };
            if (std::any_of(pool.begin(), pool.end(), same_col))
                std::erase_if(pool, [&](const auto& x) { return !same_col(x); });
            const auto winner =
                std::min_element(pool.begin(), pool.end(), [&](const auto& x, const auto& y) {
                    return std::pair{m.elem_gid[cv[x.i].elem], cv[x.i].local_sub} <
                           std::pair{m.elem_gid[cv[y.i].elem], cv[y.i].local_sub};
                });
            return {winner->i, rank};
        }
        return {none, 0};
    };
    for (const auto i : bad) {
        const auto [j, rank] = select(i, false);
        direct[i] = target[i] = j;
        if (j != none)
            ++d.target_rank[rank];
    }
    for (const auto i : bad) {
        if (target[i] != none)
            continue;
        const auto [j, rank] = select(i, true);
        target[i] = j;
        if (j != none)
            ++d.target_rank[rank];
        else {
            ++d.no_target;
            ++d.by_layer[cv[i].attr.layer][2];
            if (std::any_of(candidates[i].begin(), candidates[i].end(), [&](const auto& x) {
                    return cv[x.i].tau < kTauStar && direct[x.i] == none;
                }))
                ++d.chain_over_2;
        }
    }
    std::map<std::size_t, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < n; ++i) {
        if (target[i] == none)
            continue;
        auto root = target[i];
        if (cv[root].tau < kTauStar)
            root = direct[root];
        check(root != none, "reference chain reaches a good root");
        groups[root].push_back(i);
    }
    d.groups = groups.size();
    for (auto& [root, members] : groups) {
        members.push_back(root);
        std::sort(members.begin(), members.end());
        d.group_over_8 += members.size() > 8 ? 1 : 0;
        d.width_deficit += width(combine(cv, members), cv[root].h) < kTauStar ? 1 : 0;
        std::vector<std::uint64_t> columns, phi;
        for (const auto i : members) {
            const auto col = static_cast<std::uint64_t>(m.elem_gid[cv[i].elem] / nz);
            auto coarse = col;
            for (int L = 1; L < m.grid_report.levels; ++L)
                coarse = parent(coarse);
            columns.push_back(coarse);
            if (!m.copper_phi.empty()) {
                const auto layer = m.attr_table.layers.at(cv[i].attr.layer);
                const auto copper = m.copper_layer_of_layer[static_cast<std::size_t>(layer - 1)];
                if (copper >= 0) {
                    const auto count = (m.axes[0].size() - 1) * (m.axes[1].size() - 1);
                    phi.push_back(std::bit_cast<std::uint64_t>(
                        m.copper_phi[static_cast<std::size_t>(copper) * count + col]));
                }
            }
        }
        d.groups_cross_coarsest += std::any_of(columns.begin(),
                                               columns.end(),
                                               [&](auto x) { return x != columns.front(); })
                                       ? 1
                                       : 0;
        d.groups_phi_mixed +=
            std::any_of(phi.begin(), phi.end(), [&](auto x) { return x != phi.front(); }) ? 1 : 0;
    }
    invariant(d);
    return d;
}

CutLayerArrays reverse_rows(const CutLayerArrays& c) {
    CutLayerArrays out;
    out.void_elem = c.void_elem;
    out.void_attribute = c.void_attribute;
    for (std::size_t r = c.cut_elem.size(); r-- > 0;) {
        out.cut_elem.push_back(c.cut_elem[r]);
        out.cut_elem_gid.push_back(c.cut_elem_gid[r]);
        for (Local s = c.sub_off[r]; s < c.sub_off[r + 1]; ++s) {
            const auto sub = static_cast<std::size_t>(s);
            out.sub_attribute.push_back(c.sub_attribute[sub]);
            out.sub_volfrac.push_back(c.sub_volfrac[sub]);
            for (Local q = c.vq_off[sub]; q < c.vq_off[sub + 1]; ++q) {
                const auto p = static_cast<std::size_t>(q);
                out.vq_w.push_back(c.vq_w[p]);
                for (unsigned a = 0; a < 3; ++a)
                    out.vq_xi[a].push_back(c.vq_xi[a][p]);
            }
            out.vq_off.push_back(static_cast<Local>(out.vq_w.size()));
            for (Local q = c.sq_off[sub]; q < c.sq_off[sub + 1]; ++q) {
                const auto p = static_cast<std::size_t>(q);
                out.sq_side.push_back(c.sq_side[p]);
                out.sq_w.push_back(c.sq_w[p]);
                for (unsigned a = 0; a < 3; ++a)
                    out.sq_xi[a].push_back(c.sq_xi[a][p]);
            }
            out.sq_off.push_back(static_cast<Local>(out.sq_w.size()));
            out.bq_off.push_back(0);
        }
        out.sub_off.push_back(static_cast<Local>(out.sub_attribute.size()));
    }
    return out;
}
void compare_reference(const HexMeshArrays& m, const CutLayerArrays& c) {
    const auto expected = reference(m, c);
    same(expected, reference(m, c, true)); // Freeze direct choices before either chain traversal.
    const auto actual = distribution(m, c);
    same(actual, expected);
    invariant(actual);
    same(actual, distribution(m, c));
    // Public API keeps no traversal knob: reverse cut rows instead. This reverses bad CV
    // input traversal while preserving their unique (GID, row-local subcell) identities.
    same(actual, distribution(m, reverse_rows(c)));
}

void analytic_slab(Real t, bool production_cut) {
    auto m = grid(1, 1, 1);
    m.attribute[0] = 1;
    CutLayerArrays c;
    if (production_cut) {
        CutOptions o;
        o.quad_degree = 6;
        o.snap_phi = 1e-16;
        c = value(build_cut_layer(std::as_const(m), {{{0, {1, 0, 0}, t}}}, o), "plane slab");
    } else
        append(m, c, 0, {slab(t)});
    check(c.sub_volfrac.size() == 1, "slab fixture contains exactly one cut subcell");
    const auto shapes = value(sub_shapes(m, c), "slab sub_shapes must succeed");
    check(shapes.size() == 1, "one shape per subcell");
    // Vhat=t, centroid=(t/2,1/2,1/2), Jhat=diag(t^3,t,t)/12; hence tau=t.
    // Two-pass summation of <= a few hundred terms has gamma_n < 1e-13. Relative
    // SPD Jacobi error O(10u), followed by sqrt, leaves >1e3 margin at 1e-9.
    near(shapes[0].theta, t, 1e-12, "slab theta");
    near(shapes[0].centroid_hat[0], t / 2, 1e-12, "slab x centroid");
    near(shapes[0].centroid_hat[1], .5, 1e-12, "slab y centroid");
    near(shapes[0].centroid_hat[2], .5, 1e-12, "slab z centroid");
    if (t >= 1e-4)
        near(shapes[0].tau / t, 1, 1e-9, "analytic slab tau/t");
    // Very thin slabs are safely between the tau bins; no relative tau claim below 1e-4.
    if (t < 1e-4) {
        const auto d = distribution(m, c);
        check(d.tau_below == std::array<std::size_t, 5>{1, 1, 1, 1, 1}, "thin slab tau histogram");
    }
}
void analytic_prism(Real degrees) {
    auto m = grid(1, 1, 1);
    m.attribute[0] = 1;
    const long double a = 1;
    const long double b =
        degrees == 45
            ? 1
            : std::tan(static_cast<long double>(degrees) * std::numbers::pi_v<long double> / 180);
    CutOptions o;
    o.quad_degree = 6;
    o.export_polyhedra = true;
    const auto c =
        value(build_cut_layer(std::as_const(m), {{{0, {1, static_cast<Real>(1 / b), 0}, 1}}}, o),
              "triangular prism cut");
    const auto shapes = value(sub_shapes(m, c), "triangular prism sub_shapes must succeed");
    check(shapes.size() == 1, "one triangular prism");
    // Right triangle vertices (0,0),(a,0),(0,b), extruded through unit z.
    // V=ab/2; centroid=(a/3,b/3,1/2). Integrating centered monomials gives
    // Jxx=a^3*b/36, Jyy=a*b^3/36, Jxy=-a^2*b^2/72, Jzz=V/12.
    const long double volume = a * b / 2;
    const long double xx = a * a * a * b / 36, yy = a * b * b * b / 36;
    const long double xy = -a * a * b * b / 72;
    const long double lambda = ((xx + yy) - std::hypot(xx - yy, 2 * xy)) / 2;
    const long double tau = std::sqrt(12 * std::min(lambda, volume / 12) / volume);
    near(shapes[0].theta, volume, 1e-12, "prism theta");
    near(shapes[0].centroid_hat[0], a / 3, 1e-12, "prism x centroid");
    near(shapes[0].centroid_hat[1], b / 3, 1e-12, "prism y centroid");
    near(shapes[0].centroid_hat[2], .5, 1e-12, "prism z centroid");
    near(shapes[0].tau / tau, 1, 1e-9, "long-double closed-form prism tau");
    if (degrees == 45)
        near(shapes[0].tau * std::sqrt(3.0), 1, 1e-12, "45-degree tau*sqrt(3)");
}

// Mirtich-style surface integration of monomials using an oriented triangle fan per face.
// Divergence theorem reduces each face to a signed origin tetrahedron: int 1=det/6,
// int x_i=V*sum(v_i)/4, int x_i*x_j=V*(sum(v_i)*sum(v_j)+sum(v_i*v_j))/20.
// This path reads exported faces only: it does not read or reuse VQ points/weights.
Moments face_moments(const CutPolyhedra& p, std::size_t poly) {
    Moments out;
    Vec first{};
    Mat second{};
    const auto point = [&](Index id) {
        Vec v{};
        for (unsigned a = 0; a < 3; ++a)
            v[a] = p.point_xi[3 * static_cast<std::size_t>(id) + a];
        return v;
    };
    for (Index q = p.poly_off[poly]; q < p.poly_off[poly + 1]; ++q) {
        const auto f = static_cast<std::size_t>(p.poly_faces[static_cast<std::size_t>(q)]);
        const auto begin = static_cast<std::size_t>(p.face_off[f]);
        const auto end = static_cast<std::size_t>(p.face_off[f + 1]);
        for (auto k = begin + 1; k + 1 < end; ++k) {
            const std::array<Vec, 3> v{
                point(p.face_conn[begin]), point(p.face_conn[k]), point(p.face_conn[k + 1])};
            const auto volume = (v[0][0] * (v[1][1] * v[2][2] - v[1][2] * v[2][1]) -
                                 v[0][1] * (v[1][0] * v[2][2] - v[1][2] * v[2][0]) +
                                 v[0][2] * (v[1][0] * v[2][1] - v[1][1] * v[2][0])) /
                                6;
            out.volume += volume;
            Vec sum{};
            for (unsigned a = 0; a < 3; ++a) {
                sum[a] = v[0][a] + v[1][a] + v[2][a];
                first[a] += volume * sum[a] / 4;
            }
            for (unsigned a = 0; a < 3; ++a)
                for (unsigned b = 0; b < 3; ++b)
                    second[a][b] += volume *
                                    (sum[a] * sum[b] + v[0][a] * v[0][b] + v[1][a] * v[1][b] +
                                     v[2][a] * v[2][b]) /
                                    20;
        }
    }
    check(out.volume > 0, "exported polyhedron faces have positive orientation");
    for (unsigned a = 0; a < 3; ++a)
        out.center[a] = first[a] / out.volume;
    for (unsigned a = 0; a < 3; ++a)
        for (unsigned b = 0; b < 3; ++b)
            out.central[a][b] = second[a][b] - out.volume * out.center[a] * out.center[b];
    return out;
}
void mirtich() {
    auto m = grid(2, 2, 1);
    std::fill(m.attribute.begin(), m.attribute.end(), 1);
    CutOptions o;
    o.export_polyhedra = true;
    o.quad_degree = 6;
    const auto c =
        value(build_cut_layer(std::as_const(m), {{{0, {1, .7, 0}, 1.35}}}, o), "Mirtich cut");
    check(c.polyhedra && !c.cut_elem.empty(), "Mirtich fixture exports cut polyhedra");
    const auto& p = *c.polyhedra;
    const auto cv = reference_cvs(m, c);
    // Check the independent oracle itself before calling the missing feature.
    for (std::size_t r = 0; r < c.cut_elem.size(); ++r) {
        const auto gid = c.cut_elem_gid[r];
        const auto found = std::find(p.parent_elem_gid.begin(), p.parent_elem_gid.end(), gid);
        check(found != p.parent_elem_gid.end(), "one exported polyhedron per cut parent");
        const auto f = face_moments(p, static_cast<std::size_t>(found - p.parent_elem_gid.begin()));
        const auto v = std::find_if(cv.begin(), cv.end(), [&](const auto& x) {
            return x.cut && m.elem_gid[x.elem] == gid;
        });
        check(v != cv.end(), "VQ oracle contains exported CV");
        near(v->moments.volume, f.volume, 1e-10, "Mirtich/VQ volume");
        for (unsigned a = 0; a < 3; ++a)
            for (unsigned b = 0; b < 3; ++b) {
                // z-independent extrusion has analytically zero xz/yz central moments.
                const bool zero = a != b && (a == 2 || b == 2);
                near(v->moments.central[a][b],
                     zero ? 0 : f.central[a][b],
                     1e-10,
                     "Mirtich/VQ central moment",
                     zero ? 1e-13L : 0);
                if (zero)
                    near(f.central[a][b], 0, 0, "Mirtich analytic zero", 1e-13L);
            }
        const auto shapes = value(sub_shapes(m, c), "Mirtich sub_shapes must succeed");
        near(shapes[r].tau, width(f, {1, 1, 1}), 1e-10, "Mirtich/public tau");
        for (unsigned a = 0; a < 3; ++a)
            near(shapes[r].centroid_hat[a], f.center[a], 1e-10, "Mirtich/public centroid");
    }
}

void histograms() {
    auto m = grid(10, 1, 1);
    CutLayerArrays c;
    constexpr std::array<Real, 10> theta{3e-12, 3e-10, 3e-8, 3e-6, 3e-4, 3e-2, .07, .15, .3, .55};
    for (std::size_t i = 0; i < theta.size(); ++i)
        append(m, c, i, {slab(theta[i])});
    const auto d = distribution(m, c);
    check(d.theta_below == std::array<std::size_t, 11>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10},
          "ten hand-derived cumulative theta counts");
    auto mt = grid(5, 1, 1);
    CutLayerArrays ct;
    constexpr std::array<Real, 5> tau{.03, .07, .15, .3, .55};
    for (std::size_t i = 0; i < tau.size(); ++i)
        append(mt, ct, i, {slab(tau[i])});
    check(distribution(mt, ct).tau_below == std::array<std::size_t, 5>{1, 2, 3, 4, 5},
          "five hand-derived cumulative tau counts");
}
void log_histogram() {
    auto m = grid(13, 1, 1);
    CutLayerArrays c;
    // Offset each decade by 3 to avoid bin boundaries; analytic accuracy is tested
    // separately at the exact required t values. Fractions are input metadata, not
    // rounded geometric differences, so strict comparison has an unambiguous oracle.
    constexpr std::array<Real, 13> t{
        3e-13, 3e-12, 3e-11, 3e-10, 3e-9, 3e-8, 3e-7, 3e-6, 3e-5, 3e-4, 3e-3, 3e-2, .5};
    for (std::size_t i = 0; i < t.size(); ++i)
        append(m, c, i, {slab(t[i])});
    check(distribution(m, c).theta_below ==
              std::array<std::size_t, 11>{1, 3, 5, 7, 9, 11, 12, 12, 12, 12, 13},
          "offset log-grid theta counts including strict .5 boundary");
    const auto shapes = value(sub_shapes(m, c), "log-grid sub_shapes");
    check(shapes.size() == t.size(), "log-grid shape count");
    for (std::size_t i = 0; i < t.size(); ++i)
        if (t[i] >= 1e-4)
            near(shapes[i].tau / t[i], 1, 1e-9, "log-grid slab accuracy");
}
void exact_log_histogram() {
    auto m = grid(13, 1, 1);
    CutLayerArrays c;
    constexpr std::array<Real, 13> t{
        1e-12, 1e-11, 1e-10, 1e-9, 1e-8, 1e-7, 1e-6, 1e-5, 1e-4, 1e-3, 1e-2, .1, .5};
    for (std::size_t i = 0; i < t.size(); ++i)
        append(m, c, i, {slab(t[i])});
    // theta is supplied metadata, so exact boundary samples need no eigenvalue
    // rounding assumption. A value equal to a bin is deliberately not below it.
    check(distribution(m, c).theta_below ==
              std::array<std::size_t, 11>{0, 2, 4, 6, 8, 10, 11, 11, 12, 12, 13},
          "exact-decade theta counts use strict less-than");
}

void ranks(unsigned bad_count, bool cross_layer) {
    auto m = grid(1, 1, bad_count + 1);
    CutLayerArrays c;
    // Thin x slabs in a z path all share their z openings. Only the last touches
    // the whole good root. First two passes can reach at most two edges.
    for (unsigned k = 0; k < bad_count; ++k) {
        auto b = slab(.1);
        if (cross_layer && k == 0)
            b.attr = 2;
        append(m, c, cell(m, 0, 0, k), {b});
    }
    m.attribute[cell(m, 0, 0, bad_count)] = 1;
    const auto d = reference(m, c);
    const std::array<std::size_t, 4> expected =
        bad_count == 1 ? std::array<std::size_t, 4>{1, 0, 0, 0}
                       : (cross_layer ? std::array<std::size_t, 4>{1, 0, 0, 1}
                                      : std::array<std::size_t, 4>{1, 0, 1, 0});
    check(d.target_rank == expected, "hand-derived direct/chain ranks");
    check(d.bad == bad_count && d.no_target == (bad_count == 3 ? 1U : 0U) && d.groups == 1,
          "path bad/no_target/group counts");
    check(d.chain_over_2 == (bad_count == 3 ? 1U : 0U),
          "three-bad path records one chain over two");
    invariant(d);
    compare_reference(m, c);
}
void rank_one_inplane() {
    auto m = grid(2, 1, 1);
    CutLayerArrays c;
    append(m, c, 0, {slab(.1, 1)});
    m.attribute[1] = 1;
    const auto expected = reference(m, c);
    check(expected.target_rank == std::array<std::size_t, 4>{1, 0, 0, 0} && expected.bad == 1 &&
              expected.no_target == 0 && expected.groups == 1,
          "isolated in-plane rank one");
    compare_reference(m, c);
}
void phi_bits_and_layer_lookup() {
    auto m = grid(2, 1, 1);
    CutLayerArrays c;
    append(m, c, 0, {slab(.1, 1)});
    m.attribute[1] = 1;
    // Layer IDs deliberately differ from attribute offsets. Numeric equality
    // would merge +0/-0; the required copper proxy compares their bits.
    m.attr_table.layers = {{"A", 2}, {"B", 1}};
    m.copper_layer_of_layer = {-1, 0};
    m.copper_phi = {0.0, -0.0};
    check(reference(m, c).groups_phi_mixed == 1, "signed-zero phi oracle");
    check(distribution(m, c).groups_phi_mixed == 1, "phi bits and layer-name lookup");
    compare_reference(m, c);
}
void cross_layer_direct() {
    auto m = grid(1, 1, 2);
    CutLayerArrays c;
    auto b = slab(.1);
    b.attr = 2;
    append(m, c, 0, {b});
    m.attribute[1] = 1;
    const auto d = reference(m, c);
    check(d.target_rank == std::array<std::size_t, 4>{0, 1, 0, 0} && d.bad == 1 &&
              d.no_target == 0 && d.groups == 1,
          "isolated rank two");
    check(d.by_layer.at("B") == std::array<std::size_t, 3>{1, 1, 0},
          "layer names come from sub_attribute");
    compare_reference(m, c);
}
void isolation(std::string_view mode) {
    auto m = grid(2, 1, 1);
    CutLayerArrays c;
    auto b = slab(.1, 1);
    append(m, c, 0, {b});
    if (mode == "body")
        m.attribute[1] = 4;
    if (mode == "void") {
        m.attribute[1] = 1;
        c.void_elem = {1};
    }
    if (mode == "edge") {
        // Retained GID 0 with a structurally absent neighbor, as after mutable cutting.
        m.attribute.resize(1);
        m.elem_gid.resize(1);
        m.hex.resize(8);
        m.vertices.resize(24);
    }
    const auto d = reference(m, c);
    check(d.bad == 1 && d.no_target == 1 && d.groups == 0 &&
              d.target_rank == std::array<std::size_t, 4>{},
          "isolated bad cell has no candidate");
    check(d.chain_over_2 == 0, "isolation is not an overlong chain");
    compare_reference(m, c);
}
void groups(unsigned bad_count, bool mixed) {
    auto m = grid(3, 3, 1);
    CutLayerArrays c;
    const auto root = cell(m, 1, 1);
    m.attribute[root] = 1;
    unsigned added = 0;
    for (unsigned j = 0; j < 3; ++j)
        for (unsigned i = 0; i < 3; ++i) {
            const auto e = cell(m, i, j);
            if (e != root && added < bad_count) {
                append(m, c, e, {slab(.3, 2, true)});
                ++added;
            }
        }
    m.copper_layer_of_layer = {0, -1};
    m.copper_phi.assign(9, .25);
    if (mixed)
        m.copper_phi[static_cast<std::size_t>(m.elem_gid[root])] = .75;
    const auto d = reference(m, c);
    // All thin z moments are centered at the whole root's midplane. With b bad
    // slabs, tau_G=sqrt((1+b*.3^3)/(1+b*.3)): b=7 -> .6193, b=8 -> .5980.
    const auto tau = std::sqrt((1 + bad_count * .027) / (1 + bad_count * .3));
    check(d.groups == 1 && d.bad == bad_count && d.no_target == 0,
          "one rooted group contains every bad cell");
    check(d.group_over_8 == (bad_count == 8 ? 1U : 0U), "group limit includes its good root");
    check(d.width_deficit == (tau < kTauStar ? 1U : 0U), "hand-derived group width deficit");
    check(d.groups_phi_mixed == (mixed ? 1U : 0U), "copper phi equality is measured per group");
    compare_reference(m, c);
    m.copper_phi.clear();
    check(distribution(m, c).groups_phi_mixed == 0, "absent copper_phi is not mixed");
    m.copper_phi.assign(9, .25);
    m.copper_layer_of_layer = {-1, -1};
    check(distribution(m, c).groups_phi_mixed == 0, "non-copper members are ignored");
}
void thin_column() {
    auto m = grid(1, 1, 3);
    CutLayerArrays c;
    for (std::size_t e = 0; e < 3; ++e)
        append(m, c, e, {slab(.1)});
    const auto d = reference(m, c);
    // No good root exists: a thin-only vertical column cannot form any group.
    check(d.bad == 3 && d.no_target == 3 && d.groups == 0 && d.width_deficit == 0 &&
              d.chain_over_2 == 3,
          "thin column without a root");
    check(d.max_bad_per_column == 3, "three bad subcells share one fine column");
    compare_reference(m, c);
}
void coarse_columns(unsigned left, int L) {
    auto m = grid(8, 8, 1, L + 1);
    CutLayerArrays c;
    const auto k = cell(m, left, 0), root = cell(m, left + 1, 0);
    append(m, c, k, {slab(.1, 1)});
    m.attribute[root] = 1;
    const auto d = reference(m, c);
    // x=3/4 straddles both the width-2 and width-4 boundaries: applying parent()
    // twice still gives different columns. The brief requires L=0/1; its public
    // hierarchy rule extends these counts to {1,1,1}, not the plan's {1,1,0}.
    // x=2/3 agrees after one parent(), giving {1,0,0}.
    const auto expected = L == 0 || left == 3 ? 1U : 0U;
    check(d.groups == 1 && d.groups_cross_coarsest == expected,
          "hand-derived coarsest-column pair");
    compare_reference(m, c);
}

void scoring(std::string_view stage) {
    auto m = grid(3, 3, 3);
    CutLayerArrays c;
    const auto k = cell(m, 1, 1, 1);
    const auto xm = cell(m, 0, 1, 1), ym = cell(m, 1, 0, 1), zp = cell(m, 1, 1, 2);
    auto b = slab(.1, stage == "column" || stage == "global-area-window" ? 0 : 2, true);
    std::size_t winner = ym, loser = xm;
    if (stage == "score") {
        // A z neighbor restores tau=1; a lateral neighbor leaves tau<1. Give the
        // latter larger opening so the score stage must precede the area stage.
        winner = zp;
        loser = xm;
        b.opening[5] = .01;
    } else if (stage == "rank") {
        // A cross-layer z root has a better score, but the same-layer y root
        // must win rank one before scoring rank two is considered.
        winner = ym;
        loser = zp;
        b.opening[5] = .1;
    } else if (stage == "area") {
        // +/- lateral shifts are spectrally identical; area beats smaller GID.
        winner = xm;
        loser = ym;
        b.opening[0] = .1;
        b.opening[2] = .05;
    } else if (stage == "column") {
        // Thin x, y- and z+ neighbors are related by an orthogonal reflection.
        // Scores and areas tie; z+ has the same fine column despite its larger GID.
        winner = zp;
        loser = ym;
    } else if (stage == "global-area-window") {
        // Three equal scores. Areas differ by 0, .75e-12, 1.5e-12 relatively.
        // The same-column z candidate is outside the GLOBAL maximum window;
        // a non-transitive pairwise comparator would incorrectly admit it.
        const auto yp = cell(m, 1, 2, 1);
        m.attribute[yp] = 1;
        b.opening[2] = .1;
        b.opening[3] = .1 * (1 - .75e-12);
        b.opening[5] = .1 * (1 - 1.5e-12);
        winner = ym;
        loser = zp;
    } else {
        check(stage == "gid", "known scoring stage");
        // Same tau, area and column preference: y- has smaller Morton GID than x-.
        check(m.elem_gid[ym] < m.elem_gid[xm], "GID fixture ordering");
    }
    append(m, c, k, {b});
    m.attribute[winner] = 1;
    m.attribute[loser] = stage == "rank" ? 2 : 1;
    m.copper_layer_of_layer = {0, -1};
    m.copper_phi.assign(stage == "rank" ? 18 : 9, .75);
    if (stage == "rank")
        m.copper_layer_of_layer = {0, 1};
    const auto nz = static_cast<Index>(m.axes[2].size() - 1);
    m.copper_phi[static_cast<std::size_t>(m.elem_gid[k] / nz)] = .25;
    m.copper_phi[static_cast<std::size_t>(m.elem_gid[winner] / nz)] = .25;
    const auto d = reference(m, c);
    check(d.bad == 1 && d.groups == 1 && d.target_rank == std::array<std::size_t, 4>{1, 0, 0, 0},
          "one direct winner in scoring fixture");
    check(d.groups_phi_mixed == 0, "winning target selected by score/area/column/GID (phi marker)");
    check(d.groups_cross_coarsest == (winner == zp ? 0U : 1U), "winning target fine-column marker");
    compare_reference(m, c);
}
void ambiguous(bool tied) {
    auto m = grid(2, 1, 3);
    CutLayerArrays c;
    m.attr_table.layers["C"] = 3;
    m.attr_table.entries.push_back({"C", "", 1, 1});
    auto k = slab(.1, 2, tied);
    k.attr = 5;
    append(m, c, cell(m, 0, 0, 1), {k});
    auto low = slab(.2, 2), high = slab(.2, 2);
    high.lo[2] = .8;
    high.hi[2] = 1;
    high.attr = 2;
    append(m, c, cell(m, 1, 0, 1), {low, high});
    m.attribute[cell(m, 1, 0, 0)] = 1;
    m.attribute[cell(m, 1, 0, 2)] = 2;
    m.copper_layer_of_layer = {0, 1, 2};
    m.copper_phi = {.25, .25, .75, .75, tied ? .25 : .75, tied ? .25 : .75};
    const auto d = reference(m, c);
    // Both disjoint neighbor subcells touch xmin, so both qualify under the area
    // proxy. Each has its own direct good root. K∪high has greater z spread than
    // K∪low and wins rank four; layer C/B phi=.75, layer A phi=.25 makes the
    // selected root observable. Picking low would create a mixed-phi group.
    // In the tied variant K is centered at z=.5: reflection exchanges low/high
    // without changing the spectrum, so the final (GID,s) tie-break must pick s=0.
    // Setting layer C phi=.25 makes that winner observable instead.
    check(d.ambiguous_neighbor == 1, "one ambiguous side, not two ambiguous candidates");
    check(d.target_rank == std::array<std::size_t, 4>{2, 0, 0, 1} && d.bad == 3 &&
              d.no_target == 0 && d.groups == 2,
          "two direct roots and one cross-layer chain");
    check(d.groups_phi_mixed == 0,
          tied ? "equal scores choose row-local subcell zero"
               : "analytic high subcell wins K-union-B score");
    near(d.max_open_area_mismatch,
         .5,
         1e-14,
         "opening mismatch uses physical areas and min sharing");
    compare_reference(m, c);
}
void shape_order_and_scaling() {
    auto m = grid(2, 1, 1);
    CutLayerArrays c;
    // Translate and anisotropically stretch parents. Local moments must still
    // produce the same theta/tau; the public centroid is in [0,1]^3 coordinates.
    for (std::size_t q = 0; q < m.vertices.size(); q += 3) {
        m.vertices[q] = 10 + 2 * m.vertices[q];
        m.vertices[q + 1] = -7 + 3 * m.vertices[q + 1];
        m.vertices[q + 2] = 100 + 5 * m.vertices[q + 2];
    }
    m.axes = {{{10, 12, 14}, {-7, -4}, {100, 105}}};
    auto second = slab(.2);
    second.lo[0] = .7;
    second.hi[0] = .9;
    append(m, c, 1, {slab(.1), second});
    append(m, c, 0, {slab(.3)});
    const auto shapes = value(sub_shapes(m, c), "ordered/scaled shapes");
    check(shapes.size() == 3, "one result per subcell including shared parent");
    constexpr std::array<Real, 3> widths{.1, .2, .3}, centers{.05, .8, .15};
    for (std::size_t i = 0; i < 3; ++i) {
        near(shapes[i].theta, widths[i], 1e-12, "ordered theta");
        near(shapes[i].tau, widths[i], 1e-9, "anisotropic parent tau");
        near(shapes[i].centroid_hat[0], centers[i], 1e-12, "row-local shape order");
    }
    compare_reference(m, c);
}
void empty() {
    auto m = grid(2, 2, 1);
    CutLayerArrays c;
    CutDistribution expected;
    expected.total_cells = 4;
    same(distribution(m, c), expected);
    const auto shapes = value(sub_shapes(m, c), "empty cut shapes");
    check(shapes.empty(), "whole cells do not appear in sub_shapes");
    // One full-size synthetic cut CV explicitly verifies analytic whole-cell tau=1.
    append(m, c, 0, {Box{}});
    const auto full = value(sub_shapes(m, c), "whole shape");
    check(full.size() == 1, "whole shape count");
    near(full[0].tau, 1, 1e-12, "whole-cell tau is one");
    near(full[0].theta, 1, 1e-12, "whole-cell theta is one");
    const auto d = distribution(m, c);
    check(d.bad == 0 && d.groups == 0 && d.tau_below == std::array<std::size_t, 5>{},
          "whole cells always good");
}

using Run = std::function<void(const std::string&, const std::function<void()>&)>;
void invalid_inputs(const Run& run) {
    auto m = grid(3, 1, 1);
    CutLayerArrays c;
    append(m, c, 0, {slab(.1)});
    append(m, c, 1, {slab(.2)});
    c.void_elem = {2};
    const auto invalid =
        [&](const std::string& name, std::string_view reason, bool shapes, auto mutate) {
            run("invalid/" + name, [&, reason, shapes, mutate] {
                auto bad_m = m;
                auto bad_c = c;
                DistributionOptions options;
                mutate(bad_m, bad_c, options);
                const auto error = [&](const auto& result) {
                    check(!result, "malformed input must be rejected");
                    check(result.error().path == "INPUT_INVALID",
                          "expected INPUT_INVALID, got [" + result.error().path + "] " +
                              result.error().reason);
                    check(result.error().reason.find(reason) != std::string::npos,
                          "specific validation reason contains '" + std::string(reason) +
                              "', got " + result.error().reason);
                };
                error(cut_distribution(bad_m, bad_c, options));
                if (shapes)
                    error(sub_shapes(bad_m, bad_c));
            });
        };
    invalid(
        "sub offset length", "sub_off", true, [](auto&, auto& x, auto&) { x.sub_off.pop_back(); });
    invalid("sub offset initial", "sub_off", true, [](auto&, auto& x, auto&) { x.sub_off[0] = 1; });
    invalid(
        "sub offset negative", "sub_off", true, [](auto&, auto& x, auto&) { x.sub_off[1] = -1; });
    invalid("sub offset decreasing", "sub_off", true, [](auto&, auto& x, auto&) {
        x.sub_off = {0, 2, 1};
    });
    invalid("sub offset terminal", "sub_off", true, [](auto&, auto& x, auto&) {
        x.sub_off.back() = 3;
    });
    invalid("sub attributes length", "sub", true, [](auto&, auto& x, auto&) {
        x.sub_attribute.pop_back();
    });
    invalid("vq offset length", "vq_off", true, [](auto&, auto& x, auto&) { x.vq_off.pop_back(); });
    invalid("vq offset initial", "vq_off", true, [](auto&, auto& x, auto&) { x.vq_off[0] = 1; });
    invalid("vq offset negative", "vq_off", true, [](auto&, auto& x, auto&) { x.vq_off[1] = -1; });
    invalid("vq offset terminal", "vq_off", true, [](auto&, auto& x, auto&) { ++x.vq_off.back(); });
    invalid(
        "vq coordinates length", "vq", true, [](auto&, auto& x, auto&) { x.vq_xi[1].pop_back(); });
    invalid("empty quadrature", "vq", true, [](auto&, auto& x, auto&) { x.vq_off[1] = 0; });
    invalid(
        "sq offset length", "sq_off", false, [](auto&, auto& x, auto&) { x.sq_off.pop_back(); });
    invalid("sq offset initial", "sq_off", false, [](auto&, auto& x, auto&) { x.sq_off[0] = 1; });
    invalid("sq offset negative", "sq_off", false, [](auto&, auto& x, auto&) { x.sq_off[1] = -1; });
    invalid(
        "sq offset terminal", "sq_off", false, [](auto&, auto& x, auto&) { ++x.sq_off.back(); });
    invalid(
        "sq coordinates length", "sq", false, [](auto&, auto& x, auto&) { x.sq_xi[2].pop_back(); });
    invalid("sq sides length", "sq", false, [](auto&, auto& x, auto&) { x.sq_side.pop_back(); });
    invalid("sq side outside range", "sq", false, [](auto&, auto& x, auto&) { x.sq_side[0] = 6; });
    invalid(
        "cut index negative", "cut_elem", true, [](auto&, auto& x, auto&) { x.cut_elem[0] = -1; });
    invalid("cut index range", "cut_elem", true, [](auto& x, auto& y, auto&) {
        y.cut_elem[0] = static_cast<Local>(x.attribute.size());
    });
    invalid("void index negative", "void_elem", true, [](auto&, auto& x, auto&) {
        x.void_elem[0] = -1;
    });
    invalid("duplicate cut", "duplicate", true, [](auto&, auto& x, auto&) {
        x.cut_elem[1] = x.cut_elem[0];
        x.cut_elem_gid[1] = x.cut_elem_gid[0];
    });
    invalid("duplicate void", "duplicate", true, [](auto&, auto& x, auto&) {
        x.void_elem.push_back(x.void_elem[0]);
    });
    invalid("cut void overlap", "overlap", true, [](auto&, auto& x, auto&) {
        x.void_elem[0] = x.cut_elem[0];
    });
    invalid("mesh attribute", "attribute", true, [](auto& x, auto&, auto&) { x.attribute[0] = 0; });
    invalid(
        "sub attribute", "attribute", true, [](auto&, auto& x, auto&) { x.sub_attribute[0] = 99; });
    invalid("zero volume", "vol", true, [](auto&, auto& x, auto&) { x.sub_volfrac[0] = 0; });
    invalid("negative volume", "vol", true, [](auto&, auto& x, auto&) { x.sub_volfrac[0] = -.1; });
    invalid("NaN volume", "vol", true, [](auto&, auto& x, auto&) {
        x.sub_volfrac[0] = std::numeric_limits<Real>::quiet_NaN();
    });
    invalid("NaN vq point", "vq", true, [](auto&, auto& x, auto&) {
        x.vq_xi[0][0] = std::numeric_limits<Real>::quiet_NaN();
    });
    invalid("infinite vq weight", "vq", true, [](auto&, auto& x, auto&) {
        x.vq_w[0] = std::numeric_limits<Real>::infinity();
    });
    invalid("zero vq total", "vq", true, [](auto&, auto& x, auto&) {
        std::fill(x.vq_w.begin(), x.vq_w.end(), 0);
    });
    invalid("NaN sq weight", "sq", false, [](auto&, auto& x, auto&) {
        x.sq_w[0] = std::numeric_limits<Real>::quiet_NaN();
    });
    invalid("negative sq weight", "sq", false, [](auto&, auto& x, auto&) { x.sq_w[0] = -1; });
    invalid("connectivity length", "hex", true, [](auto& x, auto&, auto&) { x.hex.pop_back(); });
    invalid("connectivity index", "hex", true, [](auto& x, auto&, auto&) { x.hex[0] = -1; });
    invalid("vertices nonfinite", "vert", true, [](auto& x, auto&, auto&) {
        x.vertices[0] = std::numeric_limits<Real>::infinity();
    });
    invalid("zero parent dimension", "dimension", true, [](auto& x, auto&, auto&) {
        x.vertices[18] = x.vertices[0];
    });
    invalid("axis absent", "ax", false, [](auto& x, auto&, auto&) { x.axes[0].clear(); });
    invalid("axis not increasing", "ax", false, [](auto& x, auto&, auto&) {
        x.axes[0][1] = x.axes[0][0];
    });
    invalid("axis nonfinite", "ax", false, [](auto& x, auto&, auto&) {
        x.axes[1][0] = std::numeric_limits<Real>::quiet_NaN();
    });
    invalid("gid length", "gid", false, [](auto& x, auto&, auto&) { x.elem_gid.pop_back(); });
    invalid("gid duplicate", "gid", false, [](auto& x, auto& y, auto&) {
        x.elem_gid[1] = x.elem_gid[0];
        y.cut_elem_gid[1] = x.elem_gid[0];
    });
    invalid("gid range", "gid", false, [](auto& x, auto& y, auto&) {
        x.elem_gid[0] = 3;
        y.cut_elem_gid[0] = 3;
    });
    invalid(
        "levels mismatch", "coarsest_L", false, [](auto&, auto&, auto& x) { x.coarsest_L = 1; });
    invalid("negative L", "coarsest_L", false, [](auto&, auto&, auto& x) { x.coarsest_L = -1; });
    invalid("copper mapping missing", "copper", false, [](auto& x, auto&, auto&) {
        x.copper_phi.assign(3, .5);
    });
    invalid("copper index range", "copper", false, [](auto& x, auto&, auto&) {
        x.copper_phi.assign(3, .5);
        x.copper_layer_of_layer = {1, -1};
    });
    invalid("copper field truncated", "copper", false, [](auto& x, auto&, auto&) {
        x.copper_phi.assign(2, .5);
        x.copper_layer_of_layer = {0, -1};
    });
    invalid("copper nonfinite", "copper", false, [](auto& x, auto&, auto&) {
        x.copper_phi.assign(3, std::numeric_limits<Real>::quiet_NaN());
        x.copper_layer_of_layer = {0, -1};
    });
}

void reference_grid(unsigned which) {
    auto m = grid(8, 8, which == 2 ? 4 : 2);
    std::fill(m.attribute.begin(), m.attribute.end(), 1);
    CutGeometry g;
    if (which == 0)
        g.planes = {{0, {1, .7, .2}, 6.13}};
    if (which == 1)
        g.planes = {{0, {1, .35, .1}, 6.17}, {0, {.2, 1, .15}, 6.31}};
    if (which == 2) {
        m.attr_table.entries[1].layer = "B";
        for (unsigned j = 0; j < 8; ++j)
            for (unsigned i = 0; i < 8; ++i)
                for (unsigned k = 2; k < 4; ++k)
                    m.attribute[cell(m, i, j, k)] = 2;
        g.planes = {{0, {1, 0, 0}, 4.07}};
    }
    CutOptions o;
    o.quad_degree = 2;
    const auto c = value(build_cut_layer(std::as_const(m), g, o), "fixed synthetic reference cut");
    check(!c.cut_elem.empty(), "reference geometry has cut cells");
    compare_reference(m, c);
}

#ifdef CHIPCAE_TEST_JSONCONS
void lid(Local n) {
    const auto root = std::filesystem::path{K1_ROOT};
    const auto s = value(load_stack(root / "tests/fixtures/mesh/step_ring_chamfer_lid.stack.json",
                                    root / "schema/stack-0.2.schema.json"),
                         "load lid fixture");
    auto bounding = s;
    bounding.outline.polygon.clear();
    auto o = k1::options();
    o.nx = o.ny = n;
    o.levels = 1;
    o.ranks = 1;
    o.max_ratio = 2;
    o.snap_tol = 1e-14;
    o.cell_budget = 50000;
    auto m = value(build_tensor_grid(bounding, o), "lid bounding tensor grid");
    const auto planes = value(region_cut_planes(s, m), "lid region planes");
    CutOptions options;
    options.quad_degree = 6;
    options.snap_phi = k1::threshold("snap_phi");
    options.small_sub_vf = k1::threshold("small_sub_vf");
    const auto result =
        value(apply_outline_cut(m, s.outline, options, planes), "lid outline cutter");
    check(result.has_value(), "lid fixture produces cut arrays");
    const auto& c = *result;
    const auto d = distribution(m, c);
    check(d.sub_cells == c.sub_volfrac.size(), "lid subcell count");
    check(std::is_sorted(d.theta_below.begin(), d.theta_below.end()) &&
              std::is_sorted(d.tau_below.begin(), d.tau_below.end()),
          "lid cumulative histograms");
    check(d.bad >= c.small_subs.size(), "lid bad count covers recorded small slivers");
    invariant(d);
}
#endif

Real rss_mib() {
    rusage usage{};
    check(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage");
#ifdef __APPLE__
    return static_cast<Real>(usage.ru_maxrss) / (1024 * 1024);
#else
    return static_cast<Real>(usage.ru_maxrss) / 1024;
#endif
}
struct Sample {
    Real wall_s = 0, rss_mib = 0, increment_mib = 0;
};
Sample measure(unsigned n) {
    const auto baseline = rss_mib();
    auto m = grid(n, n, 2);
    std::fill(m.attribute.begin(), m.attribute.end(), 1);
    CutOptions o;
    o.quad_degree = 2;
    const auto c = value(build_cut_layer(std::as_const(m), {{{0, {1, .7, .2}, .83 * n}}}, o),
                         "performance plane cut");
    std::array<Real, 3> times{};
    for (auto& time : times) {
        const auto begin = std::chrono::steady_clock::now();
        const auto d = distribution(m, c);
        time = std::chrono::duration<Real>(std::chrono::steady_clock::now() - begin).count();
        invariant(d);
        check(d.sub_cells == c.sub_volfrac.size(), "performance count");
    }
    std::sort(times.begin(), times.end());
    const auto peak = rss_mib();
    return {times[1], peak, std::max(0.0, peak - baseline)};
}
Sample fresh_sample(const std::string& executable, unsigned n) {
    int descriptors[2];
    check(pipe(descriptors) == 0, "measurement pipe");
    const auto child = fork();
    check(child >= 0, "measurement fork");
    if (child == 0) {
        close(descriptors[0]);
        const auto size = std::to_string(n), fd = std::to_string(descriptors[1]);
        execl(executable.c_str(),
              executable.c_str(),
              "--measure-worker",
              size.c_str(),
              fd.c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    close(descriptors[1]);
    Sample sample;
    const auto count = read(descriptors[0], &sample, sizeof(sample));
    close(descriptors[0]);
    int status = 0;
    check(waitpid(child, &status, 0) == child, "measurement waitpid");
    check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "measurement worker failed (see its missing-feature assertion)");
    check(count == static_cast<ssize_t>(sizeof(sample)), "complete measurement sample");
    return sample;
}
void performance(const std::string& executable) {
    const auto begin = std::chrono::steady_clock::now();
    std::array<Sample, 3> samples;
    constexpr std::array<unsigned, 3> sizes{16, 32, 64};
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        // Each exec starts a fresh measurement process image. RSS baseline is taken
        // before fixture allocation. Three fresh samples, each timing median-of-three calls, avoid
        // confusing a previous larger allocation's high-water mark with this sample.
        std::array<Sample, 3> trials;
        for (auto& trial : trials)
            trial = fresh_sample(executable, sizes[i]);
        std::sort(trials.begin(), trials.end(), [](const auto& a, const auto& b) {
            return a.wall_s < b.wall_s;
        });
        samples[i] = trials[1];
        std::array<Real, 3> increments{
            trials[0].increment_mib, trials[1].increment_mib, trials[2].increment_mib};
        std::sort(increments.begin(), increments.end());
        samples[i].increment_mib = increments[1];
        std::cout << std::setprecision(17) << "MEASURE n=" << sizes[i]
                  << " wall_s=" << samples[i].wall_s << " rss_mib=" << samples[i].rss_mib
                  << " rss_increment_mib=" << samples[i].increment_mib << '\n';
    }
    check(samples[0].wall_s > 0 && samples[2].wall_s / samples[0].wall_s <= 32,
          "wall(64)/wall(16) <= 32");
    // A zero/sub-MiB increment is below the useful resolution of ru_maxrss. Use a
    // documented 1 MiB denominator floor; never divide by zero or silently skip.
    check(samples[2].increment_mib / std::max(1.0, samples[0].increment_mib) <= 32,
          "RSS increment(64)/max(1MiB, increment(16)) <= 32");
    check(std::chrono::duration<Real>(std::chrono::steady_clock::now() - begin).count() <= 60,
          "synthetic performance budget <=60s");
}
} // namespace

int main(int argc, char** argv) {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard(argc, argv);
#endif
    if (argc == 4 && std::string_view(argv[1]) == "--measure-worker") {
        try {
            const auto sample = measure(static_cast<unsigned>(std::stoul(argv[2])));
            const auto written = write(std::stoi(argv[3]), &sample, sizeof(sample));
            return written == static_cast<ssize_t>(sizeof(sample)) ? 0 : 1;
        } catch (const std::exception& e) {
            std::cerr << "performance worker: " << e.what() << '\n';
            return 1;
        }
    }
    int failures = 0, cases = 0;
    const Run run = [&](const std::string& name, const std::function<void()>& test) {
        ++cases;
        try {
            test();
        } catch (const std::exception& e) {
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
            ++failures;
        }
    };
    run("empty-and-whole", empty);
    for (const auto t : {.5, .1, 1e-2, 1e-4})
        run("plane-slab/" + std::to_string(t), [=] { analytic_slab(t, true); });
    for (const auto t : {1e-6, 1e-8, 1e-12})
        run("thin-slab/exponent" + std::to_string(static_cast<int>(std::log10(t))),
            [=] { analytic_slab(t, false); });
    for (const auto angle : {10.0, 20.0, 30.0, 45.0})
        run("triangle/" + std::to_string(angle), [=] { analytic_prism(angle); });
    run("histograms", histograms);
    run("log-grid", log_histogram);
    run("exact-log-grid-theta", exact_log_histogram);
    run("Mirtich-face-integration", mirtich);
    run("rank-one", [] { ranks(1, false); });
    run("rank-one-inplane", rank_one_inplane);
    run("phi-bits-and-layer-lookup", phi_bits_and_layer_lookup);
    run("phi-with-retained-void", [] {
        // A retained void has a synthetic attribute named "void", without a stack-layer
        // entry. Only the thin solid CV and its whole-cell root participate in phi.
        auto m = grid(3, 1, 1);
        m.attribute[1] = 1;
        m.attr_table.entries.push_back({"void", "", 0, 0});
        m.attribute[2] = 5;
        m.copper_layer_of_layer = {0, -1};
        m.copper_phi.assign(3, .5);
        CutLayerArrays c;
        append(m, c, 0, {slab(.1, 1)});
        c.void_elem = {2};
        c.void_attribute = 5;
        const auto d = distribution(m, c);
        check(d.bad == 1 && d.groups == 1 && d.no_target == 0 && d.groups_phi_mixed == 0,
              "retained void does not require copper metadata or join a group");
        compare_reference(m, c);
    });
    run("rank-two", cross_layer_direct);
    run("rank-three", [] { ranks(2, false); });
    run("rank-four", [] { ranks(2, true); });
    run("over-two-chain", [] { ranks(3, false); });
    for (const auto mode : {"material", "body", "void", "edge"})
        run(std::string("isolation/") + mode, [=] { isolation(mode); });
    for (const unsigned count : {7U, 8U})
        for (const bool mixed : {false, true})
            run("groups/" + std::to_string(count + 1) + (mixed ? "/mixed" : "/equal"),
                [=] { groups(count, mixed); });
    run("thin-column-no-root", thin_column);
    for (const unsigned left : {2U, 3U})
        for (int L = 0; L < 3; ++L)
            run("coarse/" + std::to_string(left) + "/L" + std::to_string(L),
                [=] { coarse_columns(left, L); });
    for (const auto stage : {"rank", "score", "area", "column", "gid", "global-area-window"})
        run(std::string("scoring/") + stage, [=] { scoring(stage); });
    run("ambiguous-two-subcells", [] { ambiguous(false); });
    run("row-local-subcell-tie", [] { ambiguous(true); });
    run("shape-order-and-scaling", shape_order_and_scaling);
    invalid_inputs(run);
    for (unsigned i = 0; i < 3; ++i)
        run("quadratic-reference/" + std::to_string(i), [=] { reference_grid(i); });
#ifdef CHIPCAE_TEST_JSONCONS
    for (const Local n : {2, 4})
        run("lid/n" + std::to_string(n), [=] { lid(n); });
#else
    std::cout
        << "JSONCONS disabled: synthetic acceptance remains enabled; lid requires JSONCONS build\n";
#endif
    run("linear-cost", [&] { performance(std::filesystem::absolute(argv[0]).string()); });
    std::cout << "small_cell_distribution: " << failures << " failed / " << cases << " cases\n";
    return failures == 0 ? 0 : 1;
}
