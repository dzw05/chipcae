#pragma once
#include "chipcae/mesh/background/column_hierarchy.hpp"
#include "chipcae/mesh/background/hex_mesh_arrays.hpp"
#include "chipcae/mesh/cut/cut_layer.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace chipcae::mesh::cut {
inline constexpr Real kTauStar = 0.6180339887498949;
inline constexpr std::array<Real, 11> kThetaBins{
    1e-12, 1e-10, 1e-8, 1e-6, 1e-4, 1e-2, 0.05, 0.1, 0.2, 0.5, kTauStar};
inline constexpr std::array<Real, 5> kTauBins{0.05, 0.1, 0.2, 0.5, kTauStar};
struct SubShape {
    Real theta, tau;
    std::array<Real, 3> centroid_hat;
};
struct DistributionOptions {
    int coarsest_L = 0;
};
struct CutDistribution {
    std::size_t total_cells = 0, cut_cells = 0, sub_cells = 0, void_cells = 0;
    std::array<std::size_t, 11> theta_below{};
    std::array<std::size_t, 5> tau_below{};
    std::size_t bad = 0;
    std::array<std::size_t, 4> target_rank{};
    std::size_t no_target = 0, width_deficit = 0;
    std::size_t group_over_8 = 0, chain_over_2 = 0;
    std::size_t groups = 0, groups_cross_coarsest = 0, groups_phi_mixed = 0;
    std::map<std::string, std::array<std::size_t, 3>> by_layer;
    std::size_t max_bad_per_column = 0, ambiguous_neighbor = 0;
    Real max_open_area_mismatch = 0;
};

namespace distribution_detail {
using Vec = std::array<long double, 3>;
using Matrix = std::array<Vec, 3>;
// Neumaier compensation also permits signed high-order quadrature weights.
struct Sum {
    long double value = 0, correction = 0;
    void add(long double x) {
        const auto next = value + x;
        correction += std::abs(value) >= std::abs(x) ? (value - next) + x : (x - next) + value;
        value = next;
    }
    long double get() const { return value + correction; }
};
inline long double eigen_min(Matrix a) {
    // Cyclic symmetric Jacobi, without a norm-sized absolute stopping threshold:
    // a tiny diagonal eigenvalue must survive alongside order-one eigenvalues.
    for (unsigned sweep = 0; sweep < 32; ++sweep) {
        bool changed = false;
        for (unsigned p = 0; p < 2; ++p)
            for (unsigned q = p + 1; q < 3; ++q) {
                const auto off = a[p][q];
                if (off == 0 || std::abs(off) <= std::numeric_limits<long double>::epsilon() *
                                                     std::sqrt(std::abs(a[p][p])) *
                                                     std::sqrt(std::abs(a[q][q])))
                    continue;
                const auto delta = (a[q][q] - a[p][p]) / 2;
                const auto t = delta == 0
                                   ? 1.0L
                                   : off / (delta + std::copysign(std::hypot(delta, off), delta));
                const auto cosine = 1 / std::sqrt(1 + t * t), sine = t * cosine;
                a[p][p] -= t * off;
                a[q][q] += t * off;
                a[p][q] = a[q][p] = 0;
                for (unsigned r = 0; r < 3; ++r) {
                    if (r == p || r == q)
                        continue;
                    const auto rp = a[r][p], rq = a[r][q];
                    a[r][p] = a[p][r] = cosine * rp - sine * rq;
                    a[r][q] = a[q][r] = sine * rp + cosine * rq;
                }
                changed = true;
            }
        if (!changed)
            break;
    }
    return std::min({a[0][0], a[1][1], a[2][2]});
}
struct Geometry {
    Vec lo{}, h{};
};
struct Layout {
    std::array<std::size_t, 3> dims{};
    std::vector<std::size_t> row, gid_to_elem;
    std::vector<std::array<std::size_t, 2>> column_xy;
    std::vector<Geometry> geometry;
};
inline Error invalid(const std::string& reason) {
    return {"INPUT_INVALID", "cut_distribution: " + reason};
}
inline bool offsets(const std::vector<Local>& off, std::size_t rows, std::size_t count) {
    return off.size() == rows + 1 && off.front() == 0 &&
           std::all_of(off.begin(), off.end(), [](Local x) { return x >= 0; }) &&
           std::is_sorted(off.begin(), off.end()) && static_cast<std::size_t>(off.back()) == count;
}
inline Expected<Layout> validate(const HexMeshArrays& m, const CutLayerArrays& c) {
    Layout out;
    const auto n = m.attribute.size(), nc = c.cut_elem.size(), ns = c.sub_volfrac.size();
    out.row.assign(n, nc);
    for (std::size_t r = 0; r < nc; ++r) {
        const auto e = c.cut_elem[r];
        if (e < 0 || static_cast<std::size_t>(e) >= n)
            return invalid("cut_elem index out of range");
        auto& row = out.row[static_cast<std::size_t>(e)];
        if (row != nc)
            return invalid("duplicate cut_elem");
        row = r;
    }
    for (const auto e : c.void_elem) {
        if (e < 0 || static_cast<std::size_t>(e) >= n)
            return invalid("void_elem index out of range");
        auto& row = out.row[static_cast<std::size_t>(e)];
        if (row == nc + 1)
            return invalid("duplicate void_elem");
        if (row != nc)
            return invalid("cut/void overlap");
        row = nc + 1;
    }
    if (!offsets(c.sub_off, nc, ns) || c.sub_attribute.size() != ns)
        return invalid("sub_off/sub_attribute mismatch");
    if (!offsets(c.vq_off, ns, c.vq_w.size()))
        return invalid("vq_off mismatch");
    if (!offsets(c.sq_off, ns, c.sq_w.size()))
        return invalid("sq_off mismatch");
    for (unsigned a = 0; a < 3; ++a) {
        if (c.vq_xi[a].size() != c.vq_w.size())
            return invalid("vq coordinate length mismatch");
        if (c.sq_xi[a].size() != c.sq_w.size())
            return invalid("sq coordinate length mismatch");
        for (const auto x : c.vq_xi[a])
            if (!std::isfinite(x))
                return invalid("nonfinite vq coordinate");
        for (const auto x : c.sq_xi[a])
            if (!std::isfinite(x))
                return invalid("nonfinite sq coordinate");
    }
    if (c.sq_side.size() != c.sq_w.size())
        return invalid("sq_side length mismatch");
    for (std::size_t q = 0; q < c.sq_w.size(); ++q)
        if (c.sq_side[q] < -1 || c.sq_side[q] > 5 || !std::isfinite(c.sq_w[q]) || c.sq_w[q] < 0)
            return invalid("invalid sq side or weight");
    for (const auto w : c.vq_w)
        if (!std::isfinite(w))
            return invalid("nonfinite vq weight");
    for (std::size_t s = 0; s < ns; ++s) {
        if (!std::isfinite(c.sub_volfrac[s]) || c.sub_volfrac[s] <= 0)
            return invalid("sub volume must be finite and positive");
        if (c.vq_off[s] == c.vq_off[s + 1])
            return invalid("empty vq row");
        Sum volume;
        for (auto q = c.vq_off[s]; q < c.vq_off[s + 1]; ++q)
            volume.add(c.vq_w[static_cast<std::size_t>(q)]);
        if (!std::isfinite(volume.get()) || volume.get() <= 0)
            return invalid("nonpositive vq volume");
    }
    const auto valid_attr = [&](Local a) {
        return a > 0 && static_cast<std::size_t>(a) <= m.attr_table.entries.size();
    };
    for (std::size_t e = 0; e < n; ++e)
        if (out.row[e] != nc + 1 && !valid_attr(m.attribute[e]))
            return invalid("mesh attribute out of range");
    for (const auto a : c.sub_attribute)
        if (!valid_attr(a))
            return invalid("sub attribute out of range");
    if (m.vertices.size() % 3 != 0)
        return invalid("vertices length mismatch");
    for (const auto x : m.vertices)
        if (!std::isfinite(x))
            return invalid("nonfinite vertices");
    if (n > std::numeric_limits<std::size_t>::max() / 8 || m.hex.size() != 8 * n)
        return invalid("hex length mismatch");
    for (const auto v : m.hex)
        if (v < 0 || static_cast<std::size_t>(v) >= m.vertices.size() / 3)
            return invalid("hex vertex out of range");
    out.geometry.resize(n);
    for (std::size_t e = 0; e < n; ++e) {
        const auto lo = 3 * static_cast<std::size_t>(m.hex[8 * e]);
        const auto hi = 3 * static_cast<std::size_t>(m.hex[8 * e + 6]);
        for (unsigned a = 0; a < 3; ++a) {
            out.geometry[e].lo[a] = m.vertices[lo + a];
            const auto h = static_cast<long double>(m.vertices[hi + a]) - m.vertices[lo + a];
            if (!std::isfinite(h) || h <= 0)
                return invalid("parent dimension must be positive");
            out.geometry[e].h[a] = h;
        }
    }
    for (unsigned a = 0; a < 3; ++a) {
        const auto& axis = m.axes[a];
        if (axis.size() < 2 || axis.size() - 1 > std::numeric_limits<std::uint32_t>::max())
            return invalid("axes size invalid");
        for (std::size_t i = 0; i < axis.size(); ++i)
            if (!std::isfinite(axis[i]) || (i && axis[i] <= axis[i - 1]))
                return invalid("axes must be finite and increasing");
        out.dims[a] = axis.size() - 1;
    }
    const auto levels = m.grid_report.levels;
    if (levels < 1 || levels > 31)
        return invalid("coarsest_L/grid levels out of range");
    const auto L = static_cast<unsigned>(levels - 1);
    const auto scale = std::size_t{1} << L;
    if (out.dims[0] % scale || out.dims[1] % scale)
        return invalid("axes incompatible with grid levels");
    const auto nx = out.dims[0], ny = out.dims[1], nz = out.dims[2];
    if (nx > std::numeric_limits<std::size_t>::max() / ny ||
        nx * ny > std::numeric_limits<std::size_t>::max() / nz)
        return invalid("axes cell count overflow");
    const auto columns = nx * ny, cells = columns * nz;
    if (m.elem_gid.size() != n)
        return invalid("elem_gid length mismatch");
    out.gid_to_elem.assign(cells, n);
    for (std::size_t e = 0; e < n; ++e) {
        const auto gid = m.elem_gid[e];
        if (gid < 0 || static_cast<std::uint64_t>(gid) >= cells)
            return invalid("elem_gid out of range");
        auto& slot = out.gid_to_elem[static_cast<std::size_t>(gid)];
        if (slot != n)
            return invalid("duplicate elem_gid");
        slot = e;
    }
    out.column_xy.resize(columns);
    for (std::size_t j = 0; j < ny; ++j)
        for (std::size_t i = 0; i < nx; ++i) {
            const auto d = dense_index(static_cast<std::uint32_t>(nx >> L),
                                       static_cast<std::uint32_t>(ny >> L),
                                       L,
                                       static_cast<std::uint32_t>(i),
                                       static_cast<std::uint32_t>(j));
            out.column_xy[d] = {i, j};
        }
    // An empty field means no phi diagnostic; unused mapping metadata is then irrelevant.
    if (!m.copper_phi.empty()) {
        if (m.copper_phi.size() % columns)
            return invalid("copper field length mismatch");
        for (const auto x : m.copper_phi)
            if (!std::isfinite(x))
                return invalid("nonfinite copper field");
        // Only CV attributes participate. In particular, keep_void creates a
        // synthetic "void" attribute without any stack-layer copper mapping.
        std::vector<bool> active(m.attr_table.entries.size(), false);
        for (std::size_t e = 0; e < n; ++e)
            if (out.row[e] == nc)
                active[static_cast<std::size_t>(m.attribute[e] - 1)] = true;
        for (const auto a : c.sub_attribute)
            active[static_cast<std::size_t>(a - 1)] = true;
        for (std::size_t a = 0; a < active.size(); ++a) {
            if (!active[a])
                continue;
            const auto& attr = m.attr_table.entries[a];
            const auto layer = m.attr_table.layers.find(attr.layer);
            if (layer == m.attr_table.layers.end() || layer->second <= 0 ||
                static_cast<std::size_t>(layer->second) > m.copper_layer_of_layer.size())
                return invalid("copper layer mapping missing");
            const auto index = m.copper_layer_of_layer[static_cast<std::size_t>(layer->second - 1)];
            if (index < -1 ||
                (index >= 0 && static_cast<std::size_t>(index) >= m.copper_phi.size() / columns))
                return invalid("copper index out of range");
        }
    }
    return out;
}
struct Moment {
    long double volume = 0;
    // Center relative to the parent's lower corner, in physical units.
    Vec center{};
    Matrix central{};
};
struct Measured {
    SubShape shape{};
    Moment moment;
};
inline Expected<std::vector<Measured>>
measure(const HexMeshArrays&, const CutLayerArrays& c, const Layout& layout) {
    std::vector<Measured> out(c.sub_volfrac.size());
    for (std::size_t row = 0; row < c.cut_elem.size(); ++row) {
        const auto& h = layout.geometry[static_cast<std::size_t>(c.cut_elem[row])].h;
        const auto jac = h[0] * h[1] * h[2];
        for (auto si = c.sub_off[row]; si < c.sub_off[row + 1]; ++si) {
            const auto s = static_cast<std::size_t>(si);
            Sum volume;
            std::array<Sum, 3> first;
            for (auto qi = c.vq_off[s]; qi < c.vq_off[s + 1]; ++qi) {
                const auto q = static_cast<std::size_t>(qi);
                volume.add(c.vq_w[q]);
                for (unsigned a = 0; a < 3; ++a)
                    first[a].add(static_cast<long double>(c.vq_w[q]) * c.vq_xi[a][q]);
            }
            Vec center{};
            for (unsigned a = 0; a < 3; ++a)
                center[a] = first[a].get() / volume.get();
            std::array<std::array<Sum, 3>, 3> sums;
            for (auto qi = c.vq_off[s]; qi < c.vq_off[s + 1]; ++qi) {
                const auto q = static_cast<std::size_t>(qi);
                for (unsigned a = 0; a < 3; ++a)
                    for (unsigned b = a; b < 3; ++b)
                        sums[a][b].add(static_cast<long double>(c.vq_w[q]) *
                                       (c.vq_xi[a][q] - center[a]) * (c.vq_xi[b][q] - center[b]));
            }
            Matrix j{};
            auto& result = out[s];
            result.shape.theta = c.sub_volfrac[s];
            result.moment.volume = volume.get() * jac;
            for (unsigned a = 0; a < 3; ++a) {
                result.shape.centroid_hat[a] = static_cast<Real>(center[a]);
                result.moment.center[a] = center[a] * h[a];
                for (unsigned b = a; b < 3; ++b) {
                    j[a][b] = j[b][a] = sums[a][b].get();
                    result.moment.central[a][b] = result.moment.central[b][a] =
                        j[a][b] * jac * h[a] * h[b];
                }
            }
            const auto lambda = eigen_min(j);
            if (!std::isfinite(lambda) || lambda < 0 || !std::isfinite(result.moment.volume) ||
                result.moment.volume <= 0)
                return invalid("unusable vq central moments");
            result.shape.tau = static_cast<Real>(std::sqrt(12 * lambda / volume.get()));
            if (!std::isfinite(result.shape.tau))
                return invalid("unusable vq width");
        }
    }
    return out;
}
struct CV {
    std::size_t elem = 0, sub = 0;
    Local attribute = 0;
    Moment moment;
    std::array<Real, 6> opening{};
    Real tau = 1;
};
inline long double combined_width(const std::vector<CV>& cvs,
                                  const Layout& layout,
                                  const std::vector<std::size_t>& members,
                                  std::size_t reference) {
    const auto& origin = layout.geometry[cvs[reference].elem].lo;
    const auto& h = layout.geometry[cvs[reference].elem].h;
    Sum volume;
    std::array<Sum, 3> first;
    // Translate before summing, keeping distant absolute coordinates out of moments.
    const auto center = [&](const CV& cv, unsigned a) {
        return (layout.geometry[cv.elem].lo[a] - origin[a]) + cv.moment.center[a];
    };
    for (const auto i : members) {
        volume.add(cvs[i].moment.volume);
        for (unsigned a = 0; a < 3; ++a)
            first[a].add(cvs[i].moment.volume * center(cvs[i], a));
    }
    Vec centroid{};
    for (unsigned a = 0; a < 3; ++a)
        centroid[a] = first[a].get() / volume.get();
    std::array<std::array<Sum, 3>, 3> sums;
    for (const auto i : members)
        for (unsigned a = 0; a < 3; ++a)
            for (unsigned b = a; b < 3; ++b)
                sums[a][b].add(cvs[i].moment.central[a][b] + cvs[i].moment.volume *
                                                                 (center(cvs[i], a) - centroid[a]) *
                                                                 (center(cvs[i], b) - centroid[b]));
    Matrix scaled{};
    // Jhat = D^-1 J D^-1 / prod(h); Vhat = V / prod(h).
    // The common determinant cancels in lambda(Jhat)/Vhat.
    for (unsigned a = 0; a < 3; ++a)
        for (unsigned b = a; b < 3; ++b)
            scaled[a][b] = scaled[b][a] = sums[a][b].get() / (h[a] * h[b]);
    return std::sqrt(std::max(0.0L, 12 * eigen_min(scaled) / volume.get()));
}
} // namespace distribution_detail

// Unique key (elem_gid, row-local subcell); output order is cut row then subcell.
inline Expected<std::vector<SubShape>> sub_shapes(const HexMeshArrays& m, const CutLayerArrays& c) {
    auto layout = distribution_detail::validate(m, c);
    if (!layout)
        return layout.error();
    auto measured = distribution_detail::measure(m, c, layout.value());
    if (!measured)
        return measured.error();
    std::vector<SubShape> out;
    out.reserve(measured.value().size());
    for (const auto& x : measured.value())
        out.push_back(x.shape);
    return out;
}
inline Expected<CutDistribution> cut_distribution(const HexMeshArrays& m,
                                                  const CutLayerArrays& c,
                                                  const DistributionOptions& options) {
    using namespace distribution_detail;
    if (options.coarsest_L < 0 || options.coarsest_L != m.grid_report.levels - 1)
        return invalid("coarsest_L must equal grid_report.levels - 1");
    auto checked = validate(m, c);
    if (!checked)
        return checked.error();
    const auto& layout = checked.value();
    auto measured = measure(m, c, layout);
    if (!measured)
        return measured.error();
    const auto n = m.attribute.size(), nc = c.cut_elem.size();
    const auto nx = layout.dims[0], ny = layout.dims[1], nz = layout.dims[2];
    const auto L = static_cast<unsigned>(options.coarsest_L);
    CutDistribution d;
    d.total_cells = n;
    d.cut_cells = nc;
    d.sub_cells = c.sub_volfrac.size();
    d.void_cells = c.void_elem.size();
    std::vector<CV> cvs;
    std::vector<std::size_t> begin(n), end(n), bad, bad_columns(nx * ny);
    // Fixed parent-array order is independent of the input cut-row / bad traversal order.
    for (std::size_t e = 0; e < n; ++e) {
        begin[e] = cvs.size();
        const auto row = layout.row[e];
        if (row < nc) {
            const auto first = static_cast<std::size_t>(c.sub_off[row]);
            for (auto s = first; s < static_cast<std::size_t>(c.sub_off[row + 1]); ++s) {
                CV cv;
                cv.elem = e;
                cv.sub = s - first;
                cv.attribute = c.sub_attribute[s];
                cv.moment = measured.value()[s].moment;
                cv.tau = measured.value()[s].shape.tau;
                for (auto qi = c.sq_off[s]; qi < c.sq_off[s + 1]; ++qi) {
                    const auto q = static_cast<std::size_t>(qi);
                    if (c.sq_side[q] >= 0)
                        cv.opening[static_cast<std::size_t>(c.sq_side[q])] += c.sq_w[q];
                }
                const auto& layer =
                    m.attr_table.entries[static_cast<std::size_t>(cv.attribute - 1)].layer;
                ++d.by_layer[layer][0];
                for (std::size_t b = 0; b < kThetaBins.size(); ++b)
                    d.theta_below[b] += c.sub_volfrac[s] < kThetaBins[b] ? 1 : 0;
                for (std::size_t b = 0; b < kTauBins.size(); ++b)
                    d.tau_below[b] += cv.tau < kTauBins[b] ? 1 : 0;
                if (cv.tau < kTauStar) {
                    bad.push_back(cvs.size());
                    ++d.bad;
                    ++d.by_layer[layer][1];
                    const auto col = static_cast<std::size_t>(m.elem_gid[e]) / nz;
                    d.max_bad_per_column = std::max(d.max_bad_per_column, ++bad_columns[col]);
                }
                cvs.push_back(cv);
            }
        } else if (row == nc) {
            CV cv;
            cv.elem = e;
            cv.attribute = m.attribute[e];
            const auto& h = layout.geometry[e].h;
            cv.moment.volume = h[0] * h[1] * h[2];
            for (unsigned a = 0; a < 3; ++a) {
                cv.moment.center[a] = h[a] / 2;
                cv.moment.central[a][a] = cv.moment.volume * h[a] * h[a] / 12;
                cv.opening[2 * a] = cv.opening[2 * a + 1] =
                    static_cast<Real>(h[(a + 1) % 3] * h[(a + 2) % 3]);
            }
            cvs.push_back(cv);
        }
        end[e] = cvs.size();
    }
    const auto count = cvs.size(), none = count;
    struct Candidate {
        std::size_t cv;
        Real area;
        long double score;
    };
    std::vector<std::vector<Candidate>> candidates(count);
    const auto attr = [&](std::size_t i) -> const AttributeRecord& {
        return m.attr_table.entries[static_cast<std::size_t>(cvs[i].attribute - 1)];
    };
    const auto column = [&](std::size_t i) {
        return static_cast<std::size_t>(m.elem_gid[cvs[i].elem]) / nz;
    };
    for (const auto i : bad) {
        const auto col = column(i);
        const auto xy = layout.column_xy[col];
        const std::array<std::size_t, 3> pos{
            xy[0], xy[1], static_cast<std::size_t>(m.elem_gid[cvs[i].elem]) % nz};
        for (unsigned side = 0; side < 6; ++side) {
            const auto opening = cvs[i].opening[side];
            if (opening <= 0)
                continue;
            const auto axis = side / 2;
            auto neighbor = pos;
            if (side % 2) {
                if (++neighbor[axis] == layout.dims[axis])
                    continue;
            } else {
                if (neighbor[axis] == 0)
                    continue;
                --neighbor[axis];
            }
            const auto dense = dense_index(static_cast<std::uint32_t>(nx >> L),
                                           static_cast<std::uint32_t>(ny >> L),
                                           L,
                                           static_cast<std::uint32_t>(neighbor[0]),
                                           static_cast<std::uint32_t>(neighbor[1]));
            const auto e = layout.gid_to_elem[dense * nz + neighbor[2]];
            if (e == n)
                continue;
            std::size_t eligible = 0;
            for (auto j = begin[e]; j < end[e]; ++j) {
                if (attr(i).material != attr(j).material || attr(i).body != attr(j).body)
                    continue;
                const auto opposite = cvs[j].opening[side ^ 1U];
                if (opposite <= 0)
                    continue;
                ++eligible;
                d.max_open_area_mismatch =
                    std::max(d.max_open_area_mismatch,
                             std::abs(opening - opposite) / std::max(opening, opposite));
                candidates[i].push_back(
                    {j, std::min(opening, opposite), combined_width(cvs, layout, {i, j}, i)});
            }
            d.ambiguous_neighbor += eligible > 1 ? 1 : 0;
        }
    }
    std::vector<std::size_t> direct(count, none), target(count, none);
    const auto select = [&](std::size_t i, bool chain) -> std::pair<std::size_t, unsigned> {
        for (unsigned rank = chain ? 2U : 0U; rank < (chain ? 4U : 2U); ++rank) {
            std::vector<Candidate> pool;
            for (const auto& candidate : candidates[i]) {
                const auto j = candidate.cv;
                const bool good = cvs[j].tau >= kTauStar;
                if ((chain ? (!good && direct[j] != none) : good) &&
                    (attr(i).layer == attr(j).layer) == (rank % 2 == 0))
                    pool.push_back(candidate);
            }
            if (pool.empty())
                continue;
            long double score_max = 0;
            for (const auto& x : pool)
                score_max = std::max(score_max, x.score);
            std::erase_if(pool, [&](const auto& x) { return x.score < score_max * (1 - 1e-12L); });
            Real area_max = 0;
            for (const auto& x : pool)
                area_max = std::max(area_max, x.area);
            std::erase_if(pool, [&](const auto& x) { return x.area < area_max * (1 - 1e-12); });
            if (std::any_of(pool.begin(), pool.end(), [&](const auto& x) {
                    return column(x.cv) == column(i);
                }))
                std::erase_if(pool, [&](const auto& x) { return column(x.cv) != column(i); });
            const auto winner =
                std::min_element(pool.begin(), pool.end(), [&](const auto& x, const auto& y) {
                    return std::pair{m.elem_gid[cvs[x.cv].elem], cvs[x.cv].sub} <
                           std::pair{m.elem_gid[cvs[y.cv].elem], cvs[y.cv].sub};
                });
            return {winner->cv, rank};
        }
        return {none, 0};
    };
    for (const auto i : bad) {
        const auto [j, rank] = select(i, false);
        direct[i] = target[i] = j;
        if (j != none)
            ++d.target_rank[rank];
    }
    // Direct choices are now frozen. Chain scores use K union B, not K union root.
    for (const auto i : bad) {
        if (target[i] != none)
            continue;
        const auto [j, rank] = select(i, true);
        target[i] = j;
        if (j != none)
            ++d.target_rank[rank];
        else {
            ++d.no_target;
            ++d.by_layer[attr(i).layer][2];
            if (std::any_of(candidates[i].begin(), candidates[i].end(), [&](const auto& x) {
                    return cvs[x.cv].tau < kTauStar && direct[x.cv] == none;
                }))
                ++d.chain_over_2;
        }
    }
    std::vector<std::vector<std::size_t>> groups(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (target[i] == none)
            continue;
        const auto root = cvs[target[i]].tau >= kTauStar ? target[i] : direct[target[i]];
        groups[root].push_back(i);
    }
    for (std::size_t root = 0; root < count; ++root) {
        auto& members = groups[root];
        if (members.empty())
            continue;
        ++d.groups;
        // Insert the root into fixed CV order without an order-dependent reduction.
        members.insert(std::lower_bound(members.begin(), members.end(), root), root);
        d.group_over_8 += members.size() > 8 ? 1 : 0;
        d.width_deficit += combined_width(cvs, layout, members, root) < kTauStar ? 1 : 0;
        std::optional<std::uint64_t> first_column, first_phi;
        bool cross = false, mixed = false;
        for (const auto i : members) {
            const auto col = column(i);
            auto coarse = static_cast<std::uint64_t>(col);
            for (unsigned level = 0; level < L; ++level)
                coarse = parent(coarse);
            if (!first_column)
                first_column = coarse;
            else
                cross |= *first_column != coarse;
            if (!m.copper_phi.empty()) {
                const auto layer = m.attr_table.layers.at(attr(i).layer);
                const auto copper = m.copper_layer_of_layer[static_cast<std::size_t>(layer - 1)];
                if (copper >= 0) {
                    const auto bits = std::bit_cast<std::uint64_t>(
                        m.copper_phi[static_cast<std::size_t>(copper) * nx * ny + col]);
                    if (!first_phi)
                        first_phi = bits;
                    else
                        mixed |= *first_phi != bits;
                }
            }
        }
        d.groups_cross_coarsest += cross ? 1 : 0;
        d.groups_phi_mixed += mixed ? 1 : 0;
    }
    return d;
}
} // namespace chipcae::mesh::cut
