#include "prism_cells.hpp"

#include "chipcae/mesh/background/tensor_grid.hpp"
#include "chipcae/mesh/cut/plane_cut.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <tuple>
#include <unistd.h>

using namespace chipcae;
using namespace chipcae::mesh;
using namespace chipcae::mesh::cut::detail;

namespace {
using Clock = std::chrono::steady_clock;
using V3 = std::array<long double, 3>;
std::string executable;
std::string scenario;

void require(bool ok, const std::string& what) {
    if (!ok)
        throw std::runtime_error(what);
}
void relative(long double actual, long double expected, long double tol = 1e-10L) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > tol * std::abs(expected)) {
        std::ostringstream message;
        message << std::setprecision(20) << "relative error: actual=" << actual
                << " expected=" << expected << " tolerance=" << tol;
        throw std::runtime_error(message.str());
    }
}
Ring2 rectangle(Real x0, Real x1, Real y0 = 0, Real y1 = 1) {
    return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}
PrismFragmentInput fragment(Index id, Ring2 ring, std::vector<Real> z = {0, 1}) {
    return {id, id + 100, 2, 3, 4, std::move(ring), std::move(z)};
}
std::uint64_t z_bits(Real z) {
    return std::bit_cast<std::uint64_t>(z == 0 ? Real{0} : z);
}
// Expected identity and thickness data come directly from the inputs. In
// particular, an output's own z0/z1 must not define its expected extrusion.
void identities(const std::vector<PrismFragmentInput>& in, const PrismMergeResult& r) {
    std::map<Index, const PrismFragmentInput*> inputs;
    for (const auto& f : in)
        require(inputs.emplace(f.fragment_id, &f).second, "unique input identity");
    std::map<Index, std::vector<const MergedPrismCell*>> columns;
    for (std::size_t i = 0; i < r.cells.size(); ++i) {
        const auto& c = r.cells[i];
        if (i > 0) {
            const auto& previous = r.cells[i - 1];
            require(std::tie(previous.layer_id, previous.aggregate_id, previous.z0) <
                        std::tie(c.layer_id, c.aggregate_id, c.z0),
                    "strict layer/aggregate/z order");
        }
        columns[c.aggregate_id].push_back(&c);
    }
    std::set<Index> assigned;
    for (const auto& [id, cells] : columns) {
        const auto& first = *cells.front();
        require(!first.source_ids.empty() && first.source_ids.front() == id &&
                    std::is_sorted(first.source_ids.begin(), first.source_ids.end()),
                "minimum sorted aggregate identity");
        const auto& reference = *inputs.at(id);
        std::set<Index> parents;
        for (const auto source : first.source_ids) {
            require(assigned.insert(source).second, "one aggregate per source identity");
            const auto& f = *inputs.at(source);
            require(f.body == reference.body && f.material_id == reference.material_id &&
                        f.layer_id == reference.layer_id &&
                        f.z_breaks.size() == reference.z_breaks.size(),
                    "compatible source identities");
            for (std::size_t k = 0; k < f.z_breaks.size(); ++k)
                require(z_bits(f.z_breaks[k]) == z_bits(reference.z_breaks[k]),
                        "complete source z table identity");
            parents.insert(f.parent_elem_gid);
        }
        const std::vector<Index> expected_parents(parents.begin(), parents.end());
        require(cells.size() == reference.z_breaks.size() - 1, "complete thickness intervals");
        for (std::size_t k = 0; k < cells.size(); ++k) {
            const auto& c = *cells[k];
            require(c.source_ids == first.source_ids && c.parent_elem_gids == expected_parents &&
                        c.body == reference.body && c.material_id == reference.material_id &&
                        c.layer_id == reference.layer_id,
                    "complete repeated aggregate provenance");
            require(
                std::bit_cast<std::uint64_t>(c.area) == std::bit_cast<std::uint64_t>(first.area) &&
                    std::bit_cast<std::uint64_t>(c.eta) == std::bit_cast<std::uint64_t>(first.eta),
                "repeated footprint metrics");
            const auto bottom = z_bits(reference.z_breaks[k]);
            const auto top = z_bits(reference.z_breaks[k + 1]);
            require(std::bit_cast<std::uint64_t>(c.z0) == bottom &&
                        std::bit_cast<std::uint64_t>(c.z1) == top,
                    "input thickness endpoints including canonical zero");
            require(c.vertices.size() >= 6 && c.vertices.size() % 2 == 0,
                    "bottom/top vertex counts");
            for (std::size_t v = 0; v < c.vertices.size(); ++v)
                require(std::bit_cast<std::uint64_t>(c.vertices[v][2]) ==
                            (v < c.vertices.size() / 2 ? bottom : top),
                        "vertex height from input z table");
        }
    }
    require(assigned.size() == in.size(), "complete source-to-aggregate mapping");
    require(r.merged_fragments == static_cast<Index>(in.size() - columns.size()),
            "merge count independent of thickness intervals");
}
PrismMergeResult success(const std::vector<PrismFragmentInput>& in, Real h = 1) {
    auto r = merge_and_extrude_prisms(in, h);
    require(static_cast<bool>(r),
            static_cast<bool>(r) ? "" : r.error().path + ": " + r.error().reason);
    identities(in, r.value());
    return r.value();
}
void error(const std::vector<PrismFragmentInput>& in, const std::string& code, Real h = 1) {
    const auto r = merge_and_extrude_prisms(in, h);
    require(!static_cast<bool>(r), "expected " + code);
    require(r.error().path == code, "expected " + code + ", got " + r.error().path);
}
long double area(const Ring2& p) {
    long double sum = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const auto& a = p[i];
        const auto& b = p[(i + 1) % p.size()];
        sum +=
            (static_cast<long double>(a[0]) - p[0][0]) *
                (static_cast<long double>(b[1]) - p[0][1]) -
            (static_cast<long double>(b[0]) - p[0][0]) * (static_cast<long double>(a[1]) - p[0][1]);
    }
    return sum / 2;
}
V3 subtract(V3 a, V3 b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
V3 cross(V3 a, V3 b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
long double dot(V3 a, V3 b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
long double norm(V3 a) {
    return std::sqrt(dot(a, a));
}

// These checks catch reversed faces, open polyhedra, reordered connectivity and
// wrong metrics. All expected geometry comes from the caller's hand coordinates.
long double
cell(const MergedPrismCell& c, const Ring2& expected, Real h = 1, Point2 origin = {0, 0}) {
    const auto n = expected.size();
    require(c.vertices.size() == 2 * n && c.faces.size() == n + 2, "prism sizes");
    std::vector<V3> v;
    for (std::size_t i = 0; i < 2 * n; ++i) {
        V3 q{(static_cast<long double>(c.vertices[i][0]) - origin[0]) / h,
             (static_cast<long double>(c.vertices[i][1]) - origin[1]) / h,
             (static_cast<long double>(c.vertices[i][2]) - c.z0) / h};
        const V3 want{(static_cast<long double>(expected[i % n][0]) - origin[0]) / h,
                      (static_cast<long double>(expected[i % n][1]) - origin[1]) / h,
                      i < n ? 0 : (static_cast<long double>(c.z1) - c.z0) / h};
        for (std::size_t d = 0; d < 3; ++d)
            require(std::abs(q[d] - want[d]) <= 1e-12L, "canonical vertex position/order");
        v.push_back(q);
    }
    std::vector<Local> bottom, top;
    for (std::size_t i = 0; i < n; ++i) {
        bottom.push_back(static_cast<Local>(n - 1 - i));
        top.push_back(static_cast<Local>(n + i));
        const auto j = (i + 1) % n;
        require(c.faces[i + 2] == std::vector<Local>{static_cast<Local>(i),
                                                     static_cast<Local>(j),
                                                     static_cast<Local>(j + n),
                                                     static_cast<Local>(i + n)},
                "side connectivity");
    }
    require(c.faces[0] == bottom && c.faces[1] == top, "bottom/top connectivity");
    std::map<std::pair<Local, Local>, int> edges;
    V3 closure{};
    long double surface = 0, volume = 0;
    for (const auto& f : c.faces) {
        V3 av{};
        for (std::size_t i = 0; i < f.size(); ++i)
            ++edges[{f[i], f[(i + 1) % f.size()]}];
        for (std::size_t i = 1; i + 1 < f.size(); ++i) {
            const auto a = v[static_cast<std::size_t>(f[0])];
            const auto b = v[static_cast<std::size_t>(f[i])];
            const auto d = v[static_cast<std::size_t>(f[i + 1])];
            const auto x = cross(subtract(b, a), subtract(d, a));
            for (std::size_t k = 0; k < 3; ++k)
                av[k] += x[k] / 2;
            volume += dot(a, cross(b, d)) / 6;
        }
        for (std::size_t k = 0; k < 3; ++k)
            closure[k] += av[k];
        surface += norm(av);
    }
    for (const auto& [e, count] : edges)
        require(count == 1 && edges.at({e.second, e.first}) == 1, "reverse directed edge partner");
    require(norm(closure) / surface <= 1e-12L, "area-vector closure");
    const auto want_area = area(expected);
    relative(c.area, want_area);
    relative(c.eta, want_area / (static_cast<long double>(h) * h));
    relative(volume, want_area / h / h * ((static_cast<long double>(c.z1) - c.z0) / h));
    return volume * h * h * h;
}

struct Segment {
    Point2 a, b;
};
long double distance(Point2 a, Point2 b) {
    return std::hypot(static_cast<long double>(a[0]) - b[0], static_cast<long double>(a[1]) - b[1]);
}
bool near(Point2 a, Point2 b) {
    return distance(a, b) <= 1e-12L;
}
std::vector<Segment> segments(const std::vector<Ring2>& rings, Point2 origin, Real h) {
    std::vector<Segment> out;
    for (const auto& ring : rings)
        for (std::size_t i = 0; i < ring.size(); ++i) {
            auto a = ring[i], b = ring[(i + 1) % ring.size()];
            for (std::size_t d = 0; d < 2; ++d) {
                a[d] = static_cast<Real>((static_cast<long double>(a[d]) - origin[d]) / h);
                b[d] = static_cast<Real>((static_cast<long double>(b[d]) - origin[d]) / h);
            }
            out.push_back({a, b});
        }
    return out;
}
std::vector<Segment> split_cancel(const std::vector<Segment>& in,
                                  const std::vector<Point2>& endpoints) {
    std::vector<Segment> split;
    for (const auto& e : in) {
        std::vector<std::pair<long double, Point2>> points{{0, e.a}, {1, e.b}};
        const long double dx = static_cast<long double>(e.b[0]) - e.a[0];
        const long double dy = static_cast<long double>(e.b[1]) - e.a[1];
        const auto len = std::hypot(dx, dy);
        for (const auto& p : endpoints) {
            const long double px = static_cast<long double>(p[0]) - e.a[0];
            const long double py = static_cast<long double>(p[1]) - e.a[1];
            const auto t = (px * dx + py * dy) / (len * len);
            if (t > 0 && t < 1 && std::abs(px * dy - py * dx) / len <= 1e-12L)
                points.emplace_back(t, p);
        }
        std::sort(points.begin(), points.end());
        for (std::size_t i = 1; i < points.size(); ++i)
            if (!near(points[i - 1].second, points[i].second))
                split.push_back({points[i - 1].second, points[i].second});
    }
    std::vector<bool> removed(split.size());
    for (std::size_t i = 0; i < split.size(); ++i) {
        if (removed[i])
            continue;
        for (std::size_t j = i + 1; j < split.size(); ++j)
            if (!removed[j] && near(split[i].a, split[j].b) && near(split[i].b, split[j].a)) {
                removed[i] = removed[j] = true;
                break;
            }
    }
    std::vector<Segment> out;
    for (std::size_t i = 0; i < split.size(); ++i)
        if (!removed[i])
            out.push_back(split[i]);
    return out;
}
// Compare directed common subedges, including inner walls of a collection.
void boundary(const PrismMergeResult& result,
              const std::vector<Ring2>& expected,
              Real h = 1,
              Point2 origin = {0, 0}) {
    std::vector<Ring2> actual;
    std::set<Index> seen;
    for (const auto& c : result.cells)
        if (seen.insert(c.aggregate_id).second) {
            Ring2 ring;
            for (std::size_t i = 0; i < c.vertices.size() / 2; ++i)
                ring.push_back({c.vertices[i][0], c.vertices[i][1]});
            actual.push_back(ring);
        }
    auto a = segments(actual, origin, h), e = segments(expected, origin, h);
    std::vector<Point2> endpoints;
    for (const auto& s : a)
        endpoints.insert(endpoints.end(), {s.a, s.b});
    for (const auto& s : e)
        endpoints.insert(endpoints.end(), {s.a, s.b});
    a = split_cancel(a, endpoints);
    e = split_cancel(e, endpoints);
    require(a.size() == e.size(), "external boundary subedge count");
    long double al = 0, el = 0;
    std::vector<bool> used(e.size());
    for (const auto& s : a) {
        bool found = false;
        al += distance(s.a, s.b);
        for (std::size_t j = 0; j < e.size(); ++j)
            if (!used[j] && near(s.a, e[j].a) && near(s.b, e[j].b)) {
                used[j] = true;
                found = true;
                break;
            }
        require(found, "boundary position/direction (including hole walls)");
    }
    for (const auto& s : e)
        el += distance(s.a, s.b);
    relative(al, el);
}
void counters(const PrismMergeResult& r, Index merges, Index small, long double total) {
    require(r.merged_fragments == merges && r.small_fragments_before == small &&
                r.small_fragments_after == 0,
            "merge/small counters");
    relative(r.area_before, total);
    relative(r.area_after, total);
}
std::vector<std::vector<Index>> groups(const PrismMergeResult& r) {
    std::vector<std::vector<Index>> out;
    std::set<Index> seen;
    for (const auto& c : r.cells) {
        require(!c.source_ids.empty() && c.aggregate_id == c.source_ids.front(), "aggregate id");
        require(std::is_sorted(c.source_ids.begin(), c.source_ids.end()) &&
                    std::adjacent_find(c.source_ids.begin(), c.source_ids.end()) ==
                        c.source_ids.end(),
                "unique sorted source IDs");
        require(std::is_sorted(c.parent_elem_gids.begin(), c.parent_elem_gids.end()) &&
                    std::adjacent_find(c.parent_elem_gids.begin(), c.parent_elem_gids.end()) ==
                        c.parent_elem_gids.end(),
                "unique sorted parent IDs");
        if (seen.insert(c.aggregate_id).second)
            out.push_back(c.source_ids);
    }
    std::sort(out.begin(), out.end());
    return out;
}
void equivalent(const PrismMergeResult& a,
                const PrismMergeResult& b,
                Real h = 1,
                Point2 origin = {0, 0}) {
    require(a.cells.size() == b.cells.size() && a.merged_fragments == b.merged_fragments &&
                a.small_fragments_before == b.small_fragments_before &&
                a.small_fragments_after == b.small_fragments_after,
            "permutation counters");
    relative(a.area_before, b.area_before);
    relative(a.area_after, b.area_after);
    for (std::size_t i = 0; i < a.cells.size(); ++i) {
        const auto& x = a.cells[i];
        const auto& y = b.cells[i];
        require(x.aggregate_id == y.aggregate_id && x.source_ids == y.source_ids &&
                    x.parent_elem_gids == y.parent_elem_gids && x.body == y.body &&
                    x.material_id == y.material_id && x.layer_id == y.layer_id &&
                    x.faces == y.faces && x.z0 == y.z0 && x.z1 == y.z1,
                "canonical metadata/order/connectivity");
        Ring2 ring;
        for (std::size_t j = 0; j < y.vertices.size() / 2; ++j)
            ring.push_back({y.vertices[j][0], y.vertices[j][1]});
        cell(x, ring, h, origin);
    }
}
std::vector<PrismFragmentInput> permuted(std::vector<PrismFragmentInput> in, int variant) {
    std::reverse(in.begin(), in.end());
    for (auto& f : in) {
        if (variant % 2)
            std::reverse(f.polygon.begin(), f.polygon.end());
        const auto shift = static_cast<std::size_t>(variant) % f.polygon.size();
        std::rotate(f.polygon.begin(),
                    f.polygon.begin() + static_cast<std::ptrdiff_t>(shift),
                    f.polygon.end());
    }
    return in;
}

// Check the cross-cell contract independently, including points in different
// aggregates and thickness intervals. Use the same extended-precision hypot
// distance as endpoint reconciliation, without any relative tolerance.
void vertex_identity(const PrismMergeResult& r) {
    constexpr Real snap_tol = 1e-14;
    std::vector<std::array<Real, 3>> vertices;
    for (const auto& c : r.cells)
        for (const auto& v : c.vertices) {
            for (const auto x : v)
                require(x != 0 || !std::signbit(x), "all coordinate zeros are positive");
            vertices.push_back(v);
        }
    for (std::size_t i = 0; i < vertices.size(); ++i)
        for (std::size_t j = 0; j < i; ++j) {
            const auto& a = vertices[i];
            const auto& b = vertices[j];
            const auto xy = std::hypot(static_cast<long double>(a[0]) - b[0],
                                       static_cast<long double>(a[1]) - b[1]);
            if (std::hypot(xy, static_cast<long double>(a[2]) - b[2]) <= snap_tol)
                for (std::size_t d = 0; d < 3; ++d)
                    require(std::bit_cast<std::uint64_t>(a[d]) ==
                                std::bit_cast<std::uint64_t>(b[d]),
                            "nearby output vertices have identical bits");
        }
}
void bitwise_vertices(const PrismMergeResult& a, const PrismMergeResult& b) {
    require(a.cells.size() == b.cells.size(), "bitwise cell counts");
    for (std::size_t i = 0; i < a.cells.size(); ++i) {
        require(a.cells[i].vertices.size() == b.cells[i].vertices.size(), "bitwise vertex counts");
        for (std::size_t j = 0; j < a.cells[i].vertices.size(); ++j)
            for (std::size_t d = 0; d < 3; ++d)
                require(std::bit_cast<std::uint64_t>(a.cells[i].vertices[j][d]) ==
                            std::bit_cast<std::uint64_t>(b.cells[i].vertices[j][d]),
                        "bitwise vertices independent of input ordering");
    }
}
void export_vertex_identity() {
    const std::vector<Real> z{-0.0, .2, .4};
    const std::vector adjacent{fragment(1, rectangle(-0.0, 1, -0.0, 1), z),
                               fragment(2, rectangle(1 + 4e-15, 2), z)};
    const auto joined = success(adjacent);
    require(joined.cells.size() == 4 && joined.merged_fragments == 0,
            "shared vertices across aggregates and intervals");
    vertex_identity(joined);
    for (const auto& c : joined.cells)
        cell(c, c.aggregate_id == 1 ? rectangle(0, 1) : rectangle(1, 2));
    require(joined.cells[2].vertices[0][0] == 1, "lexicographic shared representative");
    bitwise_vertices(joined, success(permuted(adjacent, 3)));

    // Endpoints removed by collinear cleanup still participate in the global
    // representative selection. The second layer's bottom-left corner snaps to
    // (0,.5), a raw endpoint on the first layer's straight left edge.
    auto anchor = fragment(1, {{0, 0}, {1, 0}, {1, 1}, {0, 1}, {0, .5}}, z);
    auto corner = fragment(2, rectangle(4e-15, 2, .5, 1.5), z);
    ++corner.layer_id;
    const std::vector raw{anchor, corner};
    const auto retained = success(raw);
    require(std::bit_cast<std::uint64_t>(retained.cells[2].vertices[0][0]) == 0,
            "raw collinear endpoints define representatives before cleanup");
    cell(retained.cells[2], {{0, .5}, {2, .5}, {2, 1.5}, {4e-15, 1.5}});
    vertex_identity(retained);
    for (int variant = 1; variant <= 3; ++variant)
        bitwise_vertices(retained, success(permuted(raw, variant)));

    // Five near points form three fixed representatives, never a transitive
    // cluster. Overlaid layers let each original corner survive extrusion.
    const std::array<Real, 5> offsets{0, .6e-14, 1.2e-14, 1.8e-14, 2.4e-14};
    const std::array<Real, 5> expected{0, 0, 1.2e-14, 1.2e-14, 2.4e-14};
    std::vector<PrismFragmentInput> chain;
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        auto f = fragment(static_cast<Index>(i + 1), rectangle(offsets[i], 1), z);
        f.layer_id = static_cast<Local>(i);
        chain.push_back(std::move(f));
    }
    const auto r = success(chain);
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        for (std::size_t k = 0; k < 2; ++k)
            for (std::size_t v = 0; v < 8; ++v) {
                const auto& actual = r.cells[2 * i + k].vertices[v];
                const auto& original = chain[i].polygon[v % 4];
                const Real want_x = v % 4 == 0 || v % 4 == 3 ? expected[i] : 1;
                require(std::bit_cast<std::uint64_t>(actual[0]) ==
                            std::bit_cast<std::uint64_t>(want_x),
                        "fixed greedy representatives without transitive drift");
                require(std::hypot(static_cast<long double>(actual[0]) - original[0],
                                   static_cast<long double>(actual[1]) - original[1]) <=
                            Real{1e-14},
                        "each corner moves at most snap tolerance");
            }
    }
    vertex_identity(r);
    bitwise_vertices(r, success(permuted(chain, 3)));
    auto separated = fragment(2, rectangle(2e-14, 1), z);
    ++separated.layer_id;
    const auto distinct = success({fragment(1, rectangle(0, 1), z), separated});
    require(std::bit_cast<std::uint64_t>(distinct.cells[2].vertices[0][0]) ==
                std::bit_cast<std::uint64_t>(2e-14),
            "points beyond tolerance remain distinct");
    vertex_identity(distinct);

    error({fragment(1, rectangle(0, 1), {0, 5e-15})}, "prism/input");
    error({fragment(1, rectangle(0, 1), {0, 1e-14})}, "prism/input");
    const auto lower = fragment(1, rectangle(0, 1), {-0.0, .001});
    auto upper = fragment(2, rectangle(1, 2), {0, .001 + 5e-15});
    error({lower, upper}, "prism/input");
    error(permuted({lower, upper}, 3), "prism/input");
    upper.z_breaks[1] = std::nextafter(.001, 1.0);
    error({lower, upper}, "prism/input");
    upper.z_breaks[1] = .001 + 2e-14;
    const auto distinct_z = success({lower, upper});
    vertex_identity(distinct_z);
    bitwise_vertices(distinct_z, success(permuted({lower, upper}, 3)));
    vertex_identity(success({fragment(1, rectangle(0, 1), {0, 2e-14})}));
}
void test_export() {
    const auto square = rectangle(0, 1);
    auto in = std::vector{fragment(7, square, {0, .2, .4})};
    const auto r = success(in);
    counters(r, 0, 0, 1);
    require(r.cells.size() == 2, "two thickness cells");
    for (std::size_t i = 0; i < r.cells.size(); ++i) {
        const auto& c = r.cells[i];
        require(c.layer_id == 4 && c.body == 2 && c.material_id == 3, "identity preserved");
        require(c.source_ids == std::vector<Index>{7} &&
                    c.parent_elem_gids == std::vector<Index>{107},
                "provenance preserved");
        require(c.z0 == in[0].z_breaks[i] && c.z1 == in[0].z_breaks[i + 1], "z order");
        relative(cell(c, square), .2L);
        relative(c.eta, 1);
    }
    boundary(r, {square});
    const Ring2 triangle{{0, 0}, {2, 0}, {0, 3}};
    const auto t = success({fragment(9, triangle, {-.2, .3})});
    relative(cell(t.cells.at(0), triangle), 1.5L);
    relative(t.cells[0].eta, 3); // eta above one must survive.
    auto other = fragment(2, rectangle(3, 4), {0, .1, .2});
    other.layer_id = 1;
    const auto ordered = success({in[0], other});
    require(ordered.cells.size() == 4 && ordered.cells[0].aggregate_id == 2 &&
                ordered.cells[1].aggregate_id == 2 && ordered.cells[2].aggregate_id == 7,
            "layer/aggregate/z ordering");
    export_vertex_identity();
}
void test_threshold() {
    const std::array<Real, 3> widths{.009, .010, .011};
    for (std::size_t i = 0; i < widths.size(); ++i) {
        const auto a = widths[i];
        const auto r = success({fragment(1, rectangle(0, a)), fragment(2, rectangle(a, 1))});
        counters(r, i == 0 ? 1 : 0, i == 0 ? 1 : 0, 1);
        require(r.cells.size() == (i == 0 ? 1 : 2), "strict threshold");
        if (i == 0)
            cell(r.cells[0], rectangle(0, 1));
        else {
            cell(r.cells[0], rectangle(0, a));
            cell(r.cells[1], rectangle(a, 1));
        }
        boundary(r, {rectangle(0, 1)});
    }
}
void test_priority() {
    const auto center = fragment(10, rectangle(0, .09, 0, .1));
    // Reaching threshold beats the .1-long left contact to another small fragment.
    const auto left = fragment(20, rectangle(-.095, 0, 0, .1));
    const auto top = fragment(30, rectangle(0, .09, .1, .3));
    const auto left_anchor =
        fragment(40, {{-.2, 0}, {-.095, 0}, {-.095, .1}, {0, .1}, {0, .3}, {-.2, .3}});
    const auto r = success({center, left, top, left_anchor});
    require(groups(r) == std::vector<std::vector<Index>>{{10, 30}, {20, 40}}, "large first");
    boundary(r, {center.polygon, left.polygon, top.polygon, left_anchor.polygon});
    const auto big_left = fragment(20, rectangle(-.2, 0, 0, .1));
    const auto longest = success({center, big_left, top});
    require(groups(longest) == std::vector<std::vector<Index>>{{10, 20}, {30}}, "longest edge");
    const auto right = fragment(5, rectangle(.09, .29, 0, .1));
    const auto tied = success({center, big_left, right});
    require(groups(tied) == std::vector<std::vector<Index>>{{5, 10}, {20}}, "minimum source tie");
    equivalent(tied, success(permuted({center, big_left, right}, 3)));
}
void test_layer_guard() {
    const auto a = fragment(1, rectangle(0, .009));
    const auto b = fragment(2, rectangle(.009, 1));
    for (int field = 0; field < 5; ++field) {
        auto other = b;
        if (field == 0)
            ++other.body;
        if (field == 1)
            ++other.material_id;
        if (field == 2)
            ++other.layer_id;
        if (field == 3)
            other.z_breaks = {0, .5, 1};
        if (field == 4)
            other.z_breaks = {0, 2};
        error({a, other}, "prism/no-neighbor");
    }
    counters(success({a, b}), 1, 1, 1);
    auto signed_zero = a;
    signed_zero.z_breaks[0] = -0.0;
    const auto r = success({signed_zero, b});
    require(!std::signbit(r.cells[0].z0), "positive canonical z zero");
    // At 128 one ULP exceeds snap_tol, isolating table identity from the
    // independent global rejection of distinct z values within snap_tol.
    auto ulp_reference = a;
    ulp_reference.z_breaks[1] = 128;
    auto ulp = b;
    ulp.z_breaks[1] = std::nextafter(128.0, 256.0);
    error({ulp_reference, ulp}, "prism/no-neighbor");
}
void test_topology() {
    const auto a = fragment(1, rectangle(0, .09, 0, .1));
    const auto b = fragment(2, rectangle(.09, .19, 0, .05));
    const Ring2 l{{0, 0}, {.19, 0}, {.19, .05}, {.09, .05}, {.09, .1}, {0, .1}};
    const auto r = success({a, b});
    counters(r, 1, 2, .014L);
    cell(r.cells.at(0), l);
    boundary(r, {l});
    error({a, fragment(2, rectangle(.09, .29, .1, .3))}, "prism/no-neighbor");
    // U plus a top bridge would close a hole. The bottom alternative is legal.
    const Ring2 u{{0, 0}, {1, 0}, {1, 1}, {.8, 1}, {.8, .2}, {.2, .2}, {.2, 1}, {0, 1}};
    const auto bridge = fragment(1, rectangle(0, 1, 1, 1.009));
    const auto wall = fragment(2, u);
    const auto alternative = fragment(3, rectangle(0, 1, 1.009, 1.03));
    error({bridge, wall}, "prism/no-neighbor");
    const auto legal = success({bridge, wall, alternative});
    require(groups(legal) == std::vector<std::vector<Index>>{{1, 3}, {2}}, "skip hole candidate");
    boundary(legal, {bridge.polygon, wall.polygon, alternative.polygon});
    cell(legal.cells[0], rectangle(0, 1, 1, 1.03));
    cell(legal.cells[1], u);
    // The illegal U contact (.4 total) outranks the legal .3 contact.
    const auto narrow_alt = fragment(3, rectangle(0, .3, 1.009, 1.109));
    const auto fallback = success({bridge, wall, narrow_alt});
    require(groups(fallback) == std::vector<std::vector<Index>>{{1, 3}, {2}},
            "illegal first fallback");
    boundary(fallback, {bridge.polygon, wall.polygon, narrow_alt.polygon});
}
void test_invalid() {
    const auto a = fragment(1, rectangle(0, 1));
    error({a, a}, "prism/input");
    error({fragment(1, rectangle(0, 2, 0, 2)), fragment(2, {{1, 0}, {2, 1}, {1, 2}, {0, 1}})},
          "prism/input");
    for (const auto& p : {rectangle(.5, 1.5), rectangle(.2, .8, .2, .8), rectangle(0, 1)}) {
        auto b = fragment(2, p);
        error({a, b}, "prism/input");
        for (int variant = 1; variant <= 3; ++variant)
            error(permuted({a, b}, variant), "prism/input");
        // Reverse only one ring too: raw overlap checking cannot assume the
        // rings have already been normalized to a common winding.
        std::reverse(b.polygon.begin(), b.polygon.end());
        error({a, b}, "prism/input");
        ++b.body;
        ++b.material_id;
        b.z_breaks = {3, 4};
        error({a, b}, "prism/input"); // overlap is guarded by layer, not merge identity.
        ++b.layer_id;
        require(success({a, b}).cells.size() == 2, "different layers may overlay");
    }
    const std::vector<Ring2> invalid{{},
                                     {{0, 0}, {1, 0}, {2, 0}},
                                     {{0, 0}, {1, 1}, {0, 1}, {1, 0}},
                                     {{0, 0}, {2, 2}, {0, 2}, {1, 0}}};
    for (const auto& p : invalid)
        error({fragment(1, p)}, "prism/input");
    for (const auto v :
         {std::numeric_limits<Real>::quiet_NaN(), std::numeric_limits<Real>::infinity()}) {
        for (std::size_t d = 0; d < 2; ++d) {
            auto bad = a;
            bad.polygon[0][d] = v;
            error({bad}, "prism/input");
        }
        auto bad = a;
        bad.z_breaks[1] = v;
        error({bad}, "prism/input");
        error({a}, "prism/input", v);
        error({}, "prism/input", v);
    }
    for (const Real h : {0., -1.}) {
        error({a}, "prism/input", h);
        error({}, "prism/input", h);
    }
    for (const auto& z : std::vector<std::vector<Real>>{{}, {0}, {0, 0}, {1, 0}, {0, 1, .5}}) {
        auto bad = a;
        bad.z_breaks = z;
        error({bad}, "prism/input");
    }
    auto duplicate = a;
    duplicate.polygon = {{0, 0}, {0, 0}, {1, 0}, {1, 1}, {0, 1}, {0, 0}, {0, 0}};
    equivalent(success({a}), success({duplicate}));
    const auto empty = success({});
    require(empty.cells.empty() && empty.merged_fragments == 0 &&
                empty.small_fragments_before == 0 && empty.small_fragments_after == 0 &&
                empty.area_before == 0 && empty.area_after == 0,
            "empty result");
    error({a}, "prism/input", 1e-200); // finite but eta cannot be represented.
    auto huge_z = a;
    huge_z.z_breaks = {-std::numeric_limits<Real>::max(), std::numeric_limits<Real>::max()};
    error({huge_z}, "prism/input");
    error({fragment(1, rectangle(0, 2, 0, 2), {0, std::numeric_limits<Real>::max()})},
          "prism/input");
    error({fragment(1, rectangle(0, 1e200, 0, 1e200))}, "prism/input");
}
void test_conservation() {
    auto a =
        fragment(7, {{0, 0}, {.004, 0}, {.004, .3}, {.004, .7}, {.004, 1}, {0, 1}}, {0, .2, .4});
    auto b = fragment(3, {{.004, 0}, {.008, 0}, {.008, 1}, {.004, 1}, {.004, .5}}, {0, .2, .4});
    auto c = fragment(9, rectangle(.008, .012), {0, .2, .4});
    a.parent_elem_gid = b.parent_elem_gid = 80;
    c.parent_elem_gid = 2;
    const std::vector in{a, b, c};
    const auto r = success(in);
    counters(r, 2, 3, .012L);
    require(groups(r) == std::vector<std::vector<Index>>{{3, 7, 9}}, "chained small-small groups");
    require(r.cells.size() == 2, "aggregate thickness intervals");
    for (const auto& x : r.cells) {
        require(x.parent_elem_gids == std::vector<Index>{2, 80}, "deduplicate parents separately");
        relative(cell(x, rectangle(0, .012)), .0024L);
    }
    boundary(r, {a.polygon, b.polygon, c.polygon});
    for (int v = 1; v < 8; ++v)
        equivalent(r, success(permuted(in, v)));
    // Genuine partial-edge subdivision, retained because the outlines are nonconvex.
    const auto l = fragment(12, {{0, 0}, {.009, 0}, {.009, .4}, {.004, .4}, {.004, 1}, {0, 1}});
    const auto right = fragment(20, rectangle(.009, .1, 0, .4));
    const auto partial = success({l, right});
    const Ring2 shape{{0, 0}, {.1, 0}, {.1, .4}, {.004, .4}, {.004, 1}, {0, 1}};
    cell(partial.cells.at(0), shape);
    boundary(partial, {l.polygon, right.polygon});
    const auto middle = fragment(2, rectangle(.009, .1, .2, .8));
    const auto tall = fragment(1, rectangle(0, .009));
    const Ring2 stepped{
        {0, 0}, {.009, 0}, {.009, .2}, {.1, .2}, {.1, .8}, {.009, .8}, {.009, 1}, {0, 1}};
    const auto subdivided = success({tall, middle});
    cell(subdivided.cells.at(0), stepped);
    boundary(subdivided, {tall.polygon, middle.polygon});
    // Within-tolerance endpoint contact, deterministic under ordering; beyond it is a gap.
    auto near_b = fragment(2, rectangle(.009 + 4e-15, 1));
    const auto near_a = fragment(1, rectangle(0, .009));
    const auto snapped = success({near_a, near_b});
    equivalent(snapped, success(permuted({near_a, near_b}, 3)));
    // A real overlap must be rejected even when snapping could erase it.
    error({near_a, fragment(2, rectangle(.009 - 4e-15, 1))}, "prism/input");
    near_b.polygon = rectangle(.009 + 2e-14, 1);
    error({near_a, near_b}, "prism/no-neighbor");
    auto intermediary = fragment(3, rectangle(.009 + .75e-14, 1));
    ++intermediary.layer_id;
    near_b.polygon = rectangle(.009 + 1.5e-14, 1);
    error({near_a, near_b, intermediary}, "prism/no-neighbor");
}

// Small, test-local JSON reader: fixtures use objects, arrays and scalar strings.
// Decimal strings are parsed independently in long double, never by production helpers.
struct Json {
    std::map<std::string, Json> object;
    std::vector<Json> array;
    std::string scalar;
    const Json& at(const std::string& key) const { return object.at(key); }
    long double number() const { return std::stold(scalar); }
};
class Reader {
    std::string text;
    std::size_t pos = 0;
    void space() {
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])))
            ++pos;
    }
    char take() {
        require(pos < text.size(), "unexpected JSON end");
        return text[pos++];
    }
    std::string string() {
        require(take() == '"', "JSON string");
        std::string s;
        for (char c = take(); c != '"'; c = take()) {
            require(c != '\\', "fixture JSON escapes unsupported");
            s += c;
        }
        return s;
    }
    Json value() {
        space();
        Json j;
        require(pos < text.size(), "missing JSON value");
        if (text[pos] == '{' || text[pos] == '[') {
            const bool obj = take() == '{';
            space();
            if (text[pos] == (obj ? '}' : ']')) {
                ++pos;
                return j;
            }
            for (;;) {
                space();
                if (obj) {
                    const auto key = string();
                    space();
                    require(take() == ':', "JSON colon");
                    require(j.object.emplace(key, value()).second, "duplicate JSON key");
                } else
                    j.array.push_back(value());
                space();
                const auto c = take();
                if (c == (obj ? '}' : ']'))
                    break;
                require(c == ',', "JSON comma");
            }
        } else if (text[pos] == '"')
            j.scalar = string();
        else {
            while (pos < text.size() && text[pos] != ',' && text[pos] != '}' && text[pos] != ']' &&
                   !std::isspace(static_cast<unsigned char>(text[pos])))
                j.scalar += take();
            require(!j.scalar.empty(), "JSON scalar");
        }
        return j;
    }

public:
    explicit Reader(const std::filesystem::path& path) {
        std::ifstream in(path);
        require(in.good(), "missing fixture: " + path.string());
        text.assign(std::istreambuf_iterator<char>(in), {});
    }
    Json read() {
        auto j = value();
        space();
        require(pos == text.size(), "trailing JSON");
        return j;
    }
};
Ring2 ring_json(const Json& j) {
    Ring2 ring;
    for (const auto& p : j.array) {
        require(p.array.size() == 2, "fixture point size");
        ring.push_back(
            {static_cast<Real>(p.array[0].number()), static_cast<Real>(p.array[1].number())});
    }
    return ring;
}
long double decimal_area(const Json& j) {
    long double twice = 0;
    for (std::size_t i = 0; i < j.array.size(); ++i) {
        const auto& a = j.array[i].array;
        const auto& b = j.array[(i + 1) % j.array.size()].array;
        twice += a[0].number() * b[1].number() - b[0].number() * a[1].number();
    }
    return twice / 2;
}
void test_fixture() {
    for (const std::string name : {"l_shape", "convex_split2"}) {
        const auto root = std::filesystem::path("tests/contract/fixtures/cutgeom-nc-1.0") / name;
        const auto input = Reader(root / "input.json").read();
        const auto expected = Reader(root / "expected.json").read();
        const auto exact_area = name == "l_shape" ? .00034519L : .000255L;
        const auto exact_volume = name == "l_shape" ? .00000034519L : .000000255L;
        relative(expected.at("area").number(), exact_area, 1e-12L);
        relative(expected.at("volume").number(), exact_volume, 1e-12L);
        relative(decimal_area(input.at("outline")), exact_area, 1e-12L);
        std::vector<PrismFragmentInput> in;
        long double pieces_area = 0;
        for (const auto& p : input.at("pieces").array) {
            in.push_back(fragment(static_cast<Index>(in.size() + 1), ring_json(p), {0, .001}));
            pieces_area += decimal_area(p);
        }
        relative(pieces_area, exact_area, 1e-12L);
        const auto r = success(in, .02);
        counters(r, 0, 0, exact_area);
        require(r.cells.size() == 2, "two fixture columns");
        long double volume = 0;
        for (std::size_t i = 0; i < r.cells.size(); ++i)
            volume += cell(r.cells[i], in[i].polygon, .02);
        relative(r.area_after, exact_area, 1e-12L);
        relative(volume, exact_volume, 1e-12L);
        boundary(r, {ring_json(input.at("outline"))}, .02);
        if (name == "convex_split2") {
            const auto original = in[0].polygon;
            const auto a = original[0], b = original[1], c = original[2];
            const Point2 d{b[0] + (c[0] - b[0]) / 100, b[1] + (c[1] - b[1]) / 100};
            const Ring2 small{a, b, d}, large{a, d, c};
            relative(area(small), .000001275L, 1e-12L);
            relative(area(small) / .0004L, .0031875L, 1e-12L);
            const auto split =
                success({fragment(1, small, {0, .001}), fragment(3, large, {0, .001}), in[1]}, .02);
            counters(split, 1, 1, exact_area);
            require(groups(split) == std::vector<std::vector<Index>>{{1, 3}, {2}},
                    "fixture restored");
            require(split.cells.size() == 2, "split restored two footprints");
            long double split_volume = cell(split.cells[0], original, .02);
            split_volume += cell(split.cells[1], in[1].polygon, .02);
            relative(split_volume, exact_volume, 1e-12L);
            boundary(split, {ring_json(input.at("outline"))}, .02);
            equivalent(
                split,
                success(
                    permuted({fragment(1, small, {0, .001}), fragment(3, large, {0, .001}), in[1]},
                             3),
                    .02),
                .02);
        }
    }
}
double rss_mib() {
    rusage r{};
    require(getrusage(RUSAGE_SELF, &r) == 0, "getrusage");
#if defined(__APPLE__)
    return static_cast<double>(r.ru_maxrss) / (1024 * 1024);
#else
    return static_cast<double>(r.ru_maxrss) / 1024;
#endif
}
// Production-cut acceptance: these fail if adaptation drops a column/component,
// invents a neighbor, uses compacted local IDs, or changes the existing merger.
constexpr Real cut_h = 1e-4;
struct ProductionCut {
    HexMeshArrays mesh;
    cut::CutLayerArrays cut;
};
template <class T>
T take(Expected<T> result, const std::string& context) {
    require(static_cast<bool>(result),
            static_cast<bool>(result)
                ? context
                : context + ": " + result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}
// Run every negative/fixture subcase even during RED, preserving all diagnostics.
struct CutSubcases {
    std::vector<std::string> failures;
    template <class F>
    void run(const std::string& name, F action) {
        try {
            action();
            std::cout << "SUBCASE " << name << " PASS\n";
        } catch (const std::exception& e) {
            failures.push_back(name + ": " + e.what());
            std::cout << "SUBCASE " << failures.back() << '\n';
        }
    }
    void finish() const {
        std::ostringstream message;
        for (const auto& failure : failures)
            message << failure << '\n';
        require(failures.empty(), message.str());
    }
};
HexMeshArrays cut_background(Local nx = 8,
                             Local ny = 8,
                             Real hx = cut_h,
                             Real hy = cut_h,
                             Local levels = 1,
                             bool fixture = false) {
    StackModel model;
    model.outline.box = {0, 0, nx * hx, ny * hy};
    // Deliberately reverse alphabetic order: layer IDs follow stack order.
    for (const auto& name : {"z_lower", "a_upper"}) {
        Layer layer;
        layer.name = name;
        layer.material = name;
        layer.body = "solid";
        layer.thickness = fixture ? .001 : cut_h;
        layer.n_elem_min = 2;
        model.layers.push_back(layer);
        if (fixture)
            break;
    }
    GridOptions options;
    options.nx = nx;
    options.ny = ny;
    options.levels = levels;
    auto mesh = take(build_tensor_grid(model, options), "production background");
    require(mesh.axes[0].size() == static_cast<std::size_t>(nx + 1) &&
                mesh.axes[1].size() == static_cast<std::size_t>(ny + 1),
            "background xy axis counts before cutting");
    for (std::size_t d = 0; d < 2; ++d)
        for (std::size_t i = 0; i < mesh.axes[d].size(); ++i)
            relative(mesh.axes[d][i], static_cast<long double>(i) * (d == 0 ? hx : hy), 1e-12L);
    const std::vector<Real> expected_z = fixture ? std::vector<Real>{0, .0005, .001}
                                                 : std::vector<Real>{0, 5e-5, 1e-4, 1.5e-4, 2e-4};
    require(mesh.axes[2].size() == expected_z.size(), "background z count before cutting");
    for (std::size_t k = 0; k < expected_z.size(); ++k)
        relative(mesh.axes[2][k], expected_z[k], 1e-12L);
    return mesh;
}
ProductionCut production_cut(HexMeshArrays mesh, const cut::CutGeometry& geometry) {
    cut::CutOptions options;
    options.export_polyhedra = true;
    options.quad_degree = 2;
    const auto before = mesh.elem_gid.size();
    auto result = take(cut::build_cut_layer(mesh, geometry, options), "production cutter");
    require(result.polyhedra.has_value(), "production polyhedron export enabled");
    std::cout << "PRODUCER retained=" << mesh.elem_gid.size() << " original=" << before
              << " polyhedra=" << result.polyhedra->parent_elem_gid.size() << '\n';
    return {std::move(mesh), std::move(result)};
}
cut::Plane halfspace(BodyId body, std::array<Real, 3> normal, Real offset) {
    const auto length = std::hypot(normal[0], normal[1], normal[2]);
    for (auto& x : normal)
        x /= length;
    return {body, normal, offset / length};
}
ProductionCut
plane_case(Real offset, bool slant = false, Real nz = 0, HexMeshArrays mesh = cut_background()) {
    cut::CutGeometry geometry;
    geometry.planes.push_back(
        halfspace(mesh.attr_table.bodies.at("solid"), {1, slant ? Real{1} : Real{0}, nz}, offset));
    return production_cut(std::move(mesh), geometry);
}
Index dense_at(const HexMeshArrays& mesh, std::size_t i, std::size_t j) {
    const auto level = static_cast<std::uint32_t>(mesh.grid_report.levels - 1);
    return static_cast<Index>(
        dense_index(static_cast<std::uint32_t>((mesh.axes[0].size() - 1) >> level),
                    static_cast<std::uint32_t>((mesh.axes[1].size() - 1) >> level),
                    level,
                    static_cast<std::uint32_t>(i),
                    static_cast<std::uint32_t>(j)));
}
PrismFragmentBatch adapt_cut(const ProductionCut& input) {
    const auto start = Clock::now();
    auto result = prism_fragments_from_cut(input.mesh, input.cut);
    const auto seconds = std::chrono::duration<double>(Clock::now() - start).count();
    std::cout << "ADAPT seconds=" << seconds << " RSS_MiB=" << rss_mib();
    if (result) {
        std::set<Index> columns;
        const auto nz = static_cast<Index>(input.mesh.axes[2].size() - 1);
        for (const auto& f : result.value().fragments) {
            columns.insert(f.parent_elem_gid / nz);
            for (const auto& point : f.polygon)
                for (const auto coordinate : point)
                    require(coordinate != 0 || !std::signbit(coordinate),
                            "adapted polygon zeros are canonical positive zero");
        }
        std::cout << " fragments=" << result.value().fragments.size()
                  << " participating_columns=" << columns.size()
                  << " cut=" << result.value().cut_fragments
                  << " neighbors=" << result.value().neighbor_fragments;
    } else
        std::cout << " error=" << result.error().path;
    std::cout << '\n';
    return take(std::move(result), "prism_fragments_from_cut must adapt production cut");
}
void bits_equal(Real a, Real b, const std::string& what) {
    require(std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b), what);
}
// Independent cap oracle: count undirected edge incidence, then walk the
// degree-two boundary. Production must instead cancel directed ID pairs.
Ring2 exported_cap(const ProductionCut& input, std::size_t p, bool top, std::size_t faces) {
    const auto& poly = *input.cut.polyhedra;
    const auto nz = static_cast<Index>(input.mesh.axes[2].size() - 1);
    const auto k = static_cast<std::size_t>(poly.parent_elem_gid[p] % nz);
    const auto z = input.mesh.axes[2][k + (top ? 1 : 0)];
    std::map<std::pair<Index, Index>, int> incidence;
    std::size_t count = 0;
    for (Index q = poly.poly_off[p]; q < poly.poly_off[p + 1]; ++q) {
        const auto f = static_cast<std::size_t>(poly.poly_faces[q]);
        const auto begin = poly.face_off[f], end = poly.face_off[f + 1];
        bool horizontal = true;
        for (Index v = begin; v < end; ++v)
            horizontal = horizontal && z_bits(poly.points[3 * poly.face_conn[v] + 2]) == z_bits(z);
        if (!horizontal)
            continue;
        ++count;
        for (Index v = begin; v < end; ++v) {
            const auto a = poly.face_conn[v];
            const auto b = poly.face_conn[v + 1 == end ? begin : v + 1];
            ++incidence[std::minmax(a, b)];
        }
    }
    require(count == faces, "exported horizontal cap face count");
    std::map<Index, std::vector<Index>> adjacent;
    for (const auto& [edge, n] : incidence) {
        require(n == 1 || n == 2, "cap edge incidence is manifold");
        if (n == 1) {
            adjacent[edge.first].push_back(edge.second);
            adjacent[edge.second].push_back(edge.first);
        }
    }
    require(adjacent.size() >= 3, "cap boundary is nonempty");
    for (const auto& [v, neighbors] : adjacent) {
        (void)v;
        require(neighbors.size() == 2, "cap boundary degree two");
    }
    std::set<Index> visited;
    Ring2 ring;
    const auto start = adjacent.begin()->first;
    Index previous = -1, current = start;
    do {
        require(visited.insert(current).second, "cap boundary visits each vertex once");
        ring.push_back({poly.points[3 * current], poly.points[3 * current + 1]});
        const auto& neighbors = adjacent.at(current);
        const auto next = neighbors[0] == previous ? neighbors[1] : neighbors[0];
        previous = current;
        current = next;
    } while (current != start);
    require(visited.size() == adjacent.size() && !check_simple(ring),
            "all cap faces form exactly one simple boundary loop");
    // Preserve every collinear boundary vertex until the raw cap comparison.
    const auto rotate = [](Ring2 r) {
        for (auto& point : r)
            for (auto& x : point)
                if (x == 0)
                    x = 0;
        std::rotate(r.begin(), std::min_element(r.begin(), r.end()), r.end());
        return r;
    };
    auto forward = rotate(ring);
    std::reverse(ring.begin(), ring.end());
    return std::min(forward, rotate(std::move(ring)));
}
void exported_caps(const ProductionCut& input, std::size_t p, std::size_t faces) {
    const auto bottom = exported_cap(input, p, false, faces);
    const auto top = exported_cap(input, p, true, faces);
    require(bottom.size() == top.size(), "raw combined cap vertex counts agree");
    for (std::size_t v = 0; v < bottom.size(); ++v)
        for (std::size_t d = 0; d < 2; ++d)
            bits_equal(bottom[v][d], top[v][d], "raw combined cap XY bits agree");
    std::cout << "CAPS gid=" << input.cut.polyhedra->parent_elem_gid[p] << " bottom_faces=" << faces
              << " top_faces=" << faces << " bottom_loops=1 top_loops=1 vertices=" << bottom.size()
              << '\n';
}
void batch_bits(const PrismFragmentBatch& a, const PrismFragmentBatch& b) {
    bits_equal(a.h_f, b.h_f, "deterministic h_f bits");
    require(a.cut_fragments == b.cut_fragments && a.neighbor_fragments == b.neighbor_fragments &&
                a.fragments.size() == b.fragments.size(),
            "deterministic batch counters");
    for (std::size_t i = 0; i < a.fragments.size(); ++i) {
        const auto& x = a.fragments[i];
        const auto& y = b.fragments[i];
        require(x.fragment_id == y.fragment_id && x.parent_elem_gid == y.parent_elem_gid &&
                    x.body == y.body && x.material_id == y.material_id &&
                    x.layer_id == y.layer_id && x.polygon.size() == y.polygon.size() &&
                    x.z_breaks.size() == y.z_breaks.size(),
                "deterministic fragment metadata and vector order");
        for (std::size_t v = 0; v < x.polygon.size(); ++v)
            for (std::size_t d = 0; d < 2; ++d)
                bits_equal(x.polygon[v][d], y.polygon[v][d], "deterministic polygon bits");
        for (std::size_t k = 0; k < x.z_breaks.size(); ++k)
            bits_equal(x.z_breaks[k], y.z_breaks[k], "deterministic z table bits");
    }
}
void result_bits(const PrismMergeResult& a, const PrismMergeResult& b) {
    require(a.merged_fragments == b.merged_fragments &&
                a.small_fragments_before == b.small_fragments_before &&
                a.small_fragments_after == b.small_fragments_after &&
                a.cells.size() == b.cells.size(),
            "bitwise result counters");
    bits_equal(a.area_before, b.area_before, "bitwise area_before");
    bits_equal(a.area_after, b.area_after, "bitwise area_after");
    bitwise_vertices(a, b);
    for (std::size_t i = 0; i < a.cells.size(); ++i) {
        const auto& x = a.cells[i];
        const auto& y = b.cells[i];
        require(x.aggregate_id == y.aggregate_id && x.source_ids == y.source_ids &&
                    x.parent_elem_gids == y.parent_elem_gids && x.body == y.body &&
                    x.material_id == y.material_id && x.layer_id == y.layer_id &&
                    x.faces == y.faces,
                "bitwise cell metadata, face and vector order");
        bits_equal(x.z0, y.z0, "bitwise z0");
        bits_equal(x.z1, y.z1, "bitwise z1");
        bits_equal(x.area, y.area, "bitwise cell area");
        bits_equal(x.eta, y.eta, "bitwise cell eta");
    }
}
PrismMergeResult compose_cut(const ProductionCut& input, const PrismFragmentBatch& batch) {
    const auto start = Clock::now();
    auto result = merge_cut_prisms(input.mesh, input.cut);
    std::cout << "COMPOSE seconds=" << std::chrono::duration<double>(Clock::now() - start).count()
              << " RSS_MiB=" << rss_mib() << '\n';
    auto merged = take(std::move(result), "merge_cut_prisms must compose production cut");
    const auto merge_start = Clock::now();
    const auto direct = take(merge_and_extrude_prisms(batch.fragments, batch.h_f),
                             "existing merger on adapted production fragments");
    std::cout << "MERGE fragments=" << batch.fragments.size()
              << " merges=" << direct.merged_fragments
              << " seconds=" << std::chrono::duration<double>(Clock::now() - merge_start).count()
              << " RSS_MiB=" << rss_mib() << '\n';
    result_bits(merged, direct);
    identities(batch.fragments, merged);
    auto layer_ids = input.mesh.attr_table.layers;
    for (const auto& attr : input.mesh.attr_table.entries)
        if (!layer_ids.contains(attr.layer))
            layer_ids[attr.layer] = static_cast<Local>(layer_ids.size() + 1);
    const auto nz = static_cast<Index>(input.mesh.axes[2].size() - 1);
    std::map<Index, std::size_t> retained;
    for (std::size_t e = 0; e < input.mesh.elem_gid.size(); ++e)
        retained.emplace(input.mesh.elem_gid[e], e);
    for (const auto& f : batch.fragments) {
        const auto dense = f.parent_elem_gid / nz;
        Index lowest = nz;
        for (Index k = 0; k < nz; ++k)
            if (const auto e = retained.find(dense * nz + k); e != retained.end()) {
                const auto attribute = input.mesh.attribute[e->second];
                const auto& record =
                    input.mesh.attr_table.entries.at(static_cast<std::size_t>(attribute - 1));
                if (layer_ids.at(record.layer) == f.layer_id)
                    lowest = std::min(lowest, k);
            }
        require(lowest < nz && f.parent_elem_gid == dense * nz + lowest,
                "every source parent is its layer's lowest retained interval GID");
        require(f.z_breaks.size() >= 2 && static_cast<std::size_t>(lowest) + f.z_breaks.size() <=
                                              input.mesh.axes[2].size(),
                "source z table fits background");
        for (std::size_t k = 0; k < f.z_breaks.size(); ++k)
            require(std::bit_cast<std::uint64_t>(f.z_breaks[k]) ==
                        z_bits(input.mesh.axes[2][static_cast<std::size_t>(lowest) + k]),
                    "every extrusion z endpoint has background bits");
        for (std::size_t k = 0; k + 1 < f.z_breaks.size(); ++k) {
            const auto gid = f.parent_elem_gid + static_cast<Index>(k);
            require(retained.contains(gid), "every interval GID is parent_gid+interval_index");
            const auto attribute = input.mesh.attribute[retained.at(gid)];
            const auto& record =
                input.mesh.attr_table.entries.at(static_cast<std::size_t>(attribute - 1));
            require(record.body == f.body && record.material == f.material_id &&
                        layer_ids.at(record.layer) == f.layer_id,
                    "every source keeps its retained one-based attribute record");
        }
    }
    vertex_identity(merged);
    for (const auto& c : merged.cells) {
        const auto n = c.vertices.size() / 2;
        Ring2 ring;
        for (std::size_t v = 0; v < n; ++v) {
            for (std::size_t d = 0; d < 2; ++d)
                bits_equal(c.vertices[v][d], c.vertices[v + n][d], "corresponding top/bottom xy");
            ring.push_back({c.vertices[v][0], c.vertices[v][1]});
        }
        require(!check_simple(ring).has_value(), "every merged footprint is simple");
        require(c.eta >= .01, "every merged eta reaches 1 percent");
        cell(c, ring, batch.h_f);
        relative(c.area, area(ring), 1e-12L);
        relative(c.eta, area(ring) / (static_cast<long double>(batch.h_f) * batch.h_f), 1e-12L);
    }
    return merged;
}
// Expected columns and areas are analytic, independent of cutter/polyhedron export order.
void analytic_cut(bool slant, bool noop, HexMeshArrays mesh = cut_background()) {
    const auto input = plane_case((slant  ? 4.1
                                   : noop ? 3.5
                                          : 3.005) *
                                      cut_h,
                                  slant,
                                  0,
                                  std::move(mesh));
    exported_caps(input, 0, 1);
    const auto batch = adapt_cut(input);
    const Index per_cut = slant ? 9 : 8, per_neighbor = slant ? 3 : 8;
    const Index per_merges = slant ? 5 : noop ? 0 : 8;
    const Index per_footprints = slant ? 7 : noop ? 16 : 8;
    const auto rows = input.mesh.axes[1].size() - 1;
    require(rows == 8, "analytic case has eight rows");
    require(batch.cut_fragments == 2 * per_cut && batch.neighbor_fragments == 2 * per_neighbor &&
                batch.fragments.size() == static_cast<std::size_t>(2 * (per_cut + per_neighbor)),
            "whole-batch collapsed cut/neighbor counts");
    const auto nz = static_cast<Index>(input.mesh.axes[2].size() - 1);
    std::map<std::pair<Local, Index>, Index> source;
    std::map<Index, std::pair<int, int>> xy;
    for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8; ++i)
            xy[dense_at(input.mesh, i, j)] = {i, j};
    Index minimum_dense = std::numeric_limits<Index>::max();
    int minimum_i = -1;
    for (const auto& [dense, position] : xy) {
        const auto [i, j] = position;
        if ((slant ? i + j >= 2 && i + j <= 4 : i == 2 || i == 3) && dense < minimum_dense) {
            minimum_dense = dense;
            minimum_i = i;
        }
    }
    require(minimum_i >= 0, "analytic participating column exists");
    bits_equal(batch.h_f,
               input.mesh.axes[0][static_cast<std::size_t>(minimum_i) + 1] -
                   input.mesh.axes[0][static_cast<std::size_t>(minimum_i)],
               "smallest participating dense column dx sets h_f");
    std::pair<Local, Index> previous{-1, -1};
    for (std::size_t id = 0; id < batch.fragments.size(); ++id) {
        const auto& f = batch.fragments[id];
        const auto dense = f.parent_elem_gid / nz;
        const auto [i, j] = xy.at(dense);
        const auto key = std::pair{f.layer_id, dense};
        require(key > previous && f.fragment_id == static_cast<Index>(id),
                "layer/dense order and consecutive fragment IDs");
        previous = key;
        require(source.emplace(key, f.fragment_id).second,
                "one analytic component per column/layer");
        require(f.layer_id == 1 || f.layer_id == 2, "stack-order layer IDs");
        require(f.body == input.mesh.attr_table.bodies.at("solid") && f.material_id == f.layer_id,
                "production body/material records retained");
        const auto k_bottom = static_cast<Index>(2 * (f.layer_id - 1));
        require(f.parent_elem_gid == dense * nz + k_bottom,
                "lowest interval parent_gid=dense*nz+k");
        require(f.z_breaks.size() == 3, "two intervals collapsed into one footprint");
        for (std::size_t k = 0; k < 3; ++k)
            require(std::bit_cast<std::uint64_t>(f.z_breaks[k]) ==
                        z_bits(input.mesh.axes[2][static_cast<std::size_t>(k_bottom) + k]),
                    "fragment z bits copied from background");
        for (Index k = 0; k < 2; ++k)
            require(std::find(input.mesh.elem_gid.begin(),
                              input.mesh.elem_gid.end(),
                              f.parent_elem_gid + k) != input.mesh.elem_gid.end(),
                    "interval GID=parent_gid+interval_index survives mesh compaction");
        const auto sum = i + j;
        require(slant ? sum >= 2 && sum <= 4 : i == 2 || i == 3,
                "only original cut and first-ring retained columns participate");
        const long double fraction = slant    ? (sum == 4   ? .005L
                                                 : sum == 3 ? .595L
                                                            : 1.L)
                                     : i == 2 ? 1.L
                                     : noop   ? .5L
                                              : .005L;
        relative(area(f.polygon), fraction * cut_h * cut_h, 1e-12L);
        const Real x0 = i * cut_h, y0 = j * cut_h;
        Ring2 expected;
        if (!slant)
            expected = rectangle(
                x0, i == 2 ? 3 * cut_h : (noop ? 3.5 : 3.005) * cut_h, y0, (j + 1) * cut_h);
        else if (sum == 2)
            expected = rectangle(x0, (i + 1) * cut_h, y0, (j + 1) * cut_h);
        else if (sum == 3)
            expected = {{x0, y0},
                        {(i + 1) * cut_h, y0},
                        {(i + 1) * cut_h, (j + .1) * cut_h},
                        {(i + .1) * cut_h, (j + 1) * cut_h},
                        {x0, (j + 1) * cut_h}};
        else
            expected = {{x0, y0}, {(i + .1) * cut_h, y0}, {x0, (j + .1) * cut_h}};
        expected = take(normalize_ring(expected), "analytic expected ring");
        require(f.polygon.size() == expected.size(), "analytic footprint vertex count");
        for (std::size_t v = 0; v < expected.size(); ++v)
            for (std::size_t d = 0; d < 2; ++d)
                require(std::abs(static_cast<long double>(f.polygon[v][d]) - expected[v][d]) <=
                            1e-12L * cut_h,
                        "analytic footprint coordinates and canonical cycle");
    }
    const auto result = compose_cut(input, batch);
    const long double per_area = (slant ? 5.405L : noop ? 12.L : 8.04L) * cut_h * cut_h;
    counters(result, 2 * per_merges, 2 * per_merges, 2 * per_area);
    relative(result.area_before, 2 * per_area, 1e-12L);
    relative(result.area_after, 2 * per_area, 1e-12L);
    require(result.cells.size() == static_cast<std::size_t>(4 * per_footprints),
            "whole-batch extruded cell count");
    for (const Local layer : {1, 2}) {
        std::vector<PrismFragmentInput> fragments;
        for (const auto& f : batch.fragments)
            if (f.layer_id == layer)
                fragments.push_back(f);
        const auto one = success(fragments, batch.h_f);
        counters(one, per_merges, per_merges, per_area);
        relative(one.area_before, per_area, 1e-12L);
        relative(one.area_after, per_area, 1e-12L);
        require(one.cells.size() == static_cast<std::size_t>(2 * per_footprints) &&
                    groups(one).size() == static_cast<std::size_t>(per_footprints),
                "per-layer footprint and extrusion counts");
        Index cuts = 0, neighbors = 0;
        for (const auto& f : fragments) {
            const auto [i, j] = xy.at(f.parent_elem_gid / nz);
            (slant ? i + j == 2 : i == 2) ? ++neighbors : ++cuts;
        }
        require(cuts == per_cut && neighbors == per_neighbor, "per-layer cut/neighbor counts");
        if (!slant && !noop) {
            std::vector<std::vector<Index>> expected;
            for (int j = 0; j < 8; ++j) {
                std::vector<Index> pair{source.at({layer, dense_at(input.mesh, 2, j)}),
                                        source.at({layer, dense_at(input.mesh, 3, j)})};
                std::sort(pair.begin(), pair.end());
                expected.push_back(pair);
            }
            std::sort(expected.begin(), expected.end());
            require(groups(one) == expected, "each strip merges with exactly its left neighbor");
            for (const auto& c : one.cells) {
                relative(c.area, 1.005L * cut_h * cut_h, 1e-12L);
                relative(c.eta, 1.005L, 1e-12L);
            }
        }
        if (slant) {
            for (int i = 0; i <= 4; ++i) {
                const int j = 4 - i;
                const auto triangle = source.at({layer, dense_at(input.mesh, i, j)});
                const auto& ring = batch.fragments.at(static_cast<std::size_t>(triangle)).polygon;
                Point2 lo = ring.front(), hi = lo;
                for (const auto& point : ring)
                    for (std::size_t d = 0; d < 2; ++d) {
                        lo[d] = std::min(lo[d], point[d]);
                        hi[d] = std::max(hi[d], point[d]);
                    }
                // Both candidates are already nonsmall. Their contacts are the
                // triangle's vertical/horizontal legs; longer contact wins,
                // followed by minimum source ID for bit-exact equal lengths.
                std::vector<std::pair<long double, Index>> candidates;
                if (i > 0)
                    candidates.emplace_back(static_cast<long double>(hi[1]) - lo[1],
                                            source.at({layer, dense_at(input.mesh, i - 1, j)}));
                if (j > 0)
                    candidates.emplace_back(static_cast<long double>(hi[0]) - lo[0],
                                            source.at({layer, dense_at(input.mesh, i, j - 1)}));
                std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
                    return a.first != b.first ? a.first > b.first : a.second < b.second;
                });
                for (const auto& [contact, id] : candidates) {
                    relative(contact, .1L * cut_h, 1e-12L);
                    require(id < triangle,
                            "candidate aggregate keeps its original minimum source ID");
                }
                for (const auto& c : one.cells)
                    if (std::find(c.source_ids.begin(), c.source_ids.end(), triangle) !=
                        c.source_ids.end()) {
                        require(std::find(c.source_ids.begin(),
                                          c.source_ids.end(),
                                          candidates.front().second) != c.source_ids.end(),
                                "triangle chooses common-edge neighbor by contact then minimum "
                                "source ID");
                        require(std::count_if(candidates.begin(),
                                              candidates.end(),
                                              [&](const auto& candidate) {
                                                  return std::find(c.source_ids.begin(),
                                                                   c.source_ids.end(),
                                                                   candidate.second) !=
                                                         c.source_ids.end();
                                              }) == 1,
                                "triangle joins exactly one eligible nonsmall neighbor");
                    }
            }
            // compose_cut compares every field against the unchanged merger,
            // including contact-length ranking before the source-ID tie break.
        }
    }
}
void test_from_cut_line() {
    analytic_cut(false, false);
}
void test_from_cut_slant() {
    analytic_cut(true, false);
}
void test_from_cut_noop() {
    analytic_cut(false, true);
}

template <class T>
void cut_error(const Expected<T>& result, const std::string& path) {
    require(!static_cast<bool>(result), "expected " + path);
    require(result.error().path == path, "expected " + path + ", got " + result.error().path);
}
void adapter_error(const ProductionCut& input) {
    cut_error(prism_fragments_from_cut(input.mesh, input.cut), "prism/input");
    cut_error(merge_cut_prisms(input.mesh, input.cut), "prism/input");
}
std::vector<cut::Plane> ring_planes(const Ring2& ring, BodyId body) {
    std::vector<cut::Plane> planes;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const auto a = ring[i], b = ring[(i + 1) % ring.size()];
        const auto nx = b[1] - a[1], ny = a[0] - b[0];
        planes.push_back(halfspace(body, {nx, ny, 0}, nx * a[0] + ny * a[1]));
    }
    return planes;
}
// Adapter-only inputs: disconnected solids in one cell are unreachable through
// the frozen production cutter; these two defensive cases are brief-authorized.
ProductionCut disconnected_cut() {
    ProductionCut input{cut_background(), {}};
    const auto body = input.mesh.attr_table.bodies.at("solid");
    // Retain only column zero, as the unreachable U-shaped geometry would.
    input.mesh.elem_gid.resize(4);
    input.mesh.attribute.resize(4);
    input.mesh.hex.resize(32);
    input.cut.polyhedra.emplace();
    auto& out = *input.cut.polyhedra;
    for (Index k = 0; k < 4; ++k) {
        input.cut.cut_elem.push_back(static_cast<Local>(k));
        input.cut.cut_elem_gid.push_back(k);
        // Reverse occurrence order on alternating intervals to exercise
        // matching by footprint rather than incidental producer order.
        for (int c = 0; c < 2; ++c) {
            const bool left = (k % 2 == 0 ? c == 0 : c == 1);
            const auto ring = rectangle(
                (left ? .1 : .6) * cut_h, (left ? .2 : .8) * cut_h, 0, (left ? .3 : .9) * cut_h);
            const auto base = static_cast<Index>(out.points.size() / 3);
            for (int top = 0; top < 2; ++top)
                for (const auto& xy : ring) {
                    out.points.insert(out.points.end(),
                                      {xy[0], xy[1], input.mesh.axes[2][k + top]});
                    out.point_xi.insert(out.point_xi.end(), {0, 0, 0});
                    out.point_parent_elem.push_back(static_cast<Local>(k));
                }
            const std::vector<std::vector<Index>> faces{
                {0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
            for (const auto& face : faces) {
                out.poly_faces.push_back(static_cast<Index>(out.face_off.size() - 1));
                for (const auto v : face)
                    out.face_conn.push_back(base + v);
                out.face_off.push_back(static_cast<Index>(out.face_conn.size()));
            }
            out.poly_off.push_back(static_cast<Index>(out.poly_faces.size()));
            out.parent_elem_gid.push_back(k);
            out.body.push_back(body);
            out.layer_id.push_back(static_cast<Local>(k / 2 + 1));
            out.material_id.push_back(static_cast<Local>(k / 2 + 1));
            out.cell_kind.push_back(1);
            out.volume.push_back(static_cast<Real>(area(ring)) *
                                 (input.mesh.axes[2][k + 1] - input.mesh.axes[2][k]));
            out.volfrac_ref.push_back(left ? .03 : .18);
        }
    }
    return input;
}
void test_from_cut_invalid() {
    CutSubcases cases;
    cases.run("missing polyhedra", [] {
        auto input = plane_case(3.005 * cut_h);
        input.cut.polyhedra.reset();
        adapter_error(input);
    });
    cases.run("displaced shared axis", [] {
        auto input = plane_case(3.005 * cut_h);
        input.mesh.axes[0][3] += 1e-6 * cut_h;
        adapter_error(input);
    });
    cases.run("oblique cap", [] { adapter_error(plane_case(3.005 * cut_h, false, .3)); });
    cases.run("nonsquare grid", [] {
        adapter_error(plane_case(3.005 * cut_h, false, 0, cut_background(8, 8, cut_h, 2 * cut_h)));
    });
    cases.run("empty export", [] {
        const auto input = plane_case(8 * cut_h);
        require(input.cut.polyhedra->parent_elem_gid.empty(), "producer empty-cut precondition");
        const auto batch = adapt_cut(input);
        require(batch.fragments.empty() && batch.cut_fragments == 0 &&
                    batch.neighbor_fragments == 0,
                "empty adaptation has no fragments");
        bits_equal(batch.h_f, input.mesh.axes[0][1] - input.mesh.axes[0][0], "empty h_f");
        const auto result = compose_cut(input, batch);
        require(result.cells.empty(), "empty composition cells");
        counters(result, 0, 0, 0);
    });
    cases.run("empty export still requires square grid", [] {
        adapter_error(plane_case(8 * cut_h, false, 0, cut_background(8, 8, cut_h, 2 * cut_h)));
    });
    cases.run("isolated tiny production prism", [] {
        auto mesh = cut_background();
        const auto body = mesh.attr_table.bodies.at("solid");
        cut::CutGeometry geometry;
        geometry.planes = {halfspace(body, {1, 0, 0}, .005 * cut_h),
                           halfspace(body, {0, 1, 0}, .5 * cut_h)};
        const auto input = production_cut(std::move(mesh), geometry);
        exported_caps(input, 0, 1);
        const auto batch = adapt_cut(input);
        require(batch.cut_fragments == 2 && batch.neighbor_fragments == 0 &&
                    batch.fragments.size() == 2,
                "isolated prism retained separately in each layer");
        for (const auto& f : batch.fragments)
            relative(area(f.polygon), .0025L * cut_h * cut_h, 1e-12L);
        cut_error(merge_cut_prisms(input.mesh, input.cut), "prism/no-neighbor");
    });
    cases.run("thickness-varying horizontal footprints", [] {
        auto mesh = cut_background();
        const auto body = mesh.attr_table.bodies.at("solid");
        cut::PieceUnion u;
        u.body = body;
        u.ring = rectangle(0, 3.4 * cut_h, 0, 8 * cut_h);
        // Two touching boxes have horizontal caps, but different XY footprints
        // in the two intervals of the first layer. No fabricated CutPolyhedra.
        u.pieces = {
            {halfspace(body, {1, 0, 0}, 3.2 * cut_h), halfspace(body, {0, 0, 1}, cut_h / 2)},
            {halfspace(body, {1, 0, 0}, 3.4 * cut_h), halfspace(body, {0, 0, -1}, -cut_h / 2)}};
        u.internal = {{false, true}, {false, true}};
        cut::CutGeometry geometry;
        geometry.unions.push_back(u);
        const auto input = production_cut(std::move(mesh), geometry);
        require(!input.cut.polyhedra->parent_elem_gid.empty(),
                "varying footprint producer exports");
        adapter_error(input);
    });
    // Adapter-only defensive input: the frozen production cutter rejects
    // disconnected solids in one cell. The brief explicitly permits this case.
    cases.run("disconnected same-parent components", [] {
        const auto input = disconnected_cut();
        std::map<Index, int> multiplicity;
        for (const auto gid : input.cut.polyhedra->parent_elem_gid)
            ++multiplicity[gid];
        require(multiplicity.size() == 4, "two components share each of four interval parents");
        for (const auto& [gid, count] : multiplicity) {
            (void)gid;
            require(count == 2, "producer exports disconnected same-parent components");
        }
        const auto batch = adapt_cut(input);
        require(batch.cut_fragments == 4 && batch.neighbor_fragments == 0 &&
                    batch.fragments.size() == 4,
                "disconnected components stay separate after interval collapse");
        for (std::size_t i = 0; i < batch.fragments.size(); ++i) {
            const auto& f = batch.fragments[i];
            require(f.fragment_id == static_cast<Index>(i) && f.parent_elem_gid == (i < 2 ? 0 : 2),
                    "component occurrence order, unique IDs, lowest interval parents");
            const auto& exported = *input.cut.polyhedra;
            std::vector<std::size_t> occurrences;
            for (std::size_t p = 0; p < exported.parent_elem_gid.size(); ++p)
                if (exported.parent_elem_gid[p] == f.parent_elem_gid)
                    occurrences.push_back(p);
            require(occurrences.size() == 2, "two lowest-interval component occurrences");
            const auto p = occurrences[i % 2];
            Real min_x = std::numeric_limits<Real>::infinity();
            for (Index q = exported.poly_off[p]; q < exported.poly_off[p + 1]; ++q) {
                const auto face = static_cast<std::size_t>(exported.poly_faces[q]);
                for (Index v = exported.face_off[face]; v < exported.face_off[face + 1]; ++v)
                    min_x = std::min(min_x, exported.points[3 * exported.face_conn[v]]);
            }
            const bool left = min_x < cut_h / 2;
            relative(area(f.polygon), (left ? .03L : .18L) * cut_h * cut_h, 1e-12L);
            relative(f.polygon.front()[0], (left ? .1L : .6L) * cut_h, 1e-12L);
        }
        const auto result = compose_cut(input, batch);
        require(result.cells.size() == 8, "separate disconnected component extrusions");
        counters(result, 0, 0, .42L * cut_h * cut_h);
        relative(result.area_after, .42L * cut_h * cut_h, 1e-12L);
    });
    cases.run("coplanar caps form two loops", [] {
        auto input = disconnected_cut();
        auto& poly = *input.cut.polyhedra;
        // Join the two components' face lists into one polyhedron per parent.
        // Its two disjoint bottom/top loops must never become a footprint.
        poly.poly_off = {0};
        for (std::size_t k = 0; k < 4; ++k) {
            poly.poly_off.push_back(static_cast<Index>((k + 1) * 12));
            poly.parent_elem_gid[k] = poly.parent_elem_gid[2 * k];
            poly.body[k] = poly.body[2 * k];
            poly.layer_id[k] = poly.layer_id[2 * k];
            poly.material_id[k] = poly.material_id[2 * k];
            poly.volume[k] = poly.volume[2 * k] + poly.volume[2 * k + 1];
            poly.volfrac_ref[k] = poly.volfrac_ref[2 * k] + poly.volfrac_ref[2 * k + 1];
        }
        poly.parent_elem_gid.resize(4);
        poly.body.resize(4);
        poly.layer_id.resize(4);
        poly.material_id.resize(4);
        poly.cell_kind.resize(4);
        poly.volume.resize(4);
        poly.volfrac_ref.resize(4);
        adapter_error(input);
    });
    cases.finish();
}
void test_from_cut_determinism() {
    CutSubcases cases;
    for (const bool slant : {false, true})
        cases.run(slant ? "slant bits" : "line bits", [=] {
            const auto input = plane_case((slant ? 4.1 : 3.005) * cut_h, slant);
            const auto a = adapt_cut(input), b = adapt_cut(input);
            batch_bits(a, b);
            result_bits(compose_cut(input, a), compose_cut(input, b));
        });
    cases.run("rectangular hierarchy and compacted GIDs",
              [] { analytic_cut(false, false, cut_background(12, 8, cut_h, cut_h, 2)); });
    cases.run("missing layer map uses attribute-entry order", [] {
        auto mesh = cut_background();
        mesh.attr_table.layers.clear();
        analytic_cut(false, false, std::move(mesh));
    });
    cases.finish();
}
void test_from_cut_fixture() {
    CutSubcases cases;
    for (const std::string name : {"l_shape", "v_shape", "r_shape", "l1_corner"})
        cases.run(name, [&] {
            const auto root =
                std::filesystem::path("tests/contract/fixtures/cutgeom-nc-1.0") / name;
            const auto json = Reader(root / "input.json").read();
            const auto expected = Reader(root / "expected.json").read();
            auto mesh = cut_background(8, 8, .0025, .0025, 1, true);
            for (std::size_t d = 0; d < 3; ++d) {
                relative(
                    mesh.axes[d].front(), json.at("mesh_box").array[0].array[d].number(), 1e-12L);
                relative(
                    mesh.axes[d].back(), json.at("mesh_box").array[1].array[d].number(), 1e-12L);
            }
            cut::PieceUnion u;
            u.body = mesh.attr_table.bodies.at("solid");
            u.ring = ring_json(json.at("outline"));
            for (std::size_t p = 0; p < json.at("pieces").array.size(); ++p) {
                u.pieces.push_back(ring_planes(ring_json(json.at("pieces").array[p]), u.body));
                u.internal.emplace_back();
                for (const auto& flag : json.at("internal").array[p].array)
                    u.internal.back().push_back(flag.scalar == "true");
            }
            cut::CutGeometry geometry;
            geometry.unions.push_back(u);
            const auto input = production_cut(std::move(mesh), geometry);
            if (name == "l_shape") {
                const auto& gids = input.cut.polyhedra->parent_elem_gid;
                const auto found = std::find(gids.begin(), gids.end(), Index{100});
                require(found != gids.end(), "l_shape exports parent gid=100");
                exported_caps(input, static_cast<std::size_t>(found - gids.begin()), 2);
            } else if (name == "v_shape")
                exported_caps(input, 0, 1);
            const auto batch = adapt_cut(input);
            const auto nz = static_cast<Index>(input.mesh.axes[2].size() - 1);
            const std::set<Index> cut_gids(input.cut.cut_elem_gid.begin(),
                                           input.cut.cut_elem_gid.end());
            std::set<std::pair<Local, Index>> added_neighbors;
            long double cut_area = 0, cut_volume = 0;
            for (const auto& f : batch.fragments) {
                if (cut_gids.contains(f.parent_elem_gid)) {
                    cut_area += area(f.polygon);
                    cut_volume += area(f.polygon) * (f.z_breaks.back() - f.z_breaks.front());
                } else
                    added_neighbors.insert({f.layer_id, f.parent_elem_gid / nz});
            }
            require(static_cast<Index>(batch.fragments.size() - added_neighbors.size()) ==
                            batch.cut_fragments &&
                        static_cast<Index>(added_neighbors.size()) == batch.neighbor_fragments,
                    "fixture neighbor accounting independent of cut intervals");
            // Sum *all* uncut retained cells independently. Added neighbor footprints
            // were excluded above so they are counted only here, including deeper interior.
            long double uncut_area = 0, uncut_volume = 0;
            for (std::size_t e = 0; e < input.mesh.elem_gid.size(); ++e) {
                const auto gid = input.mesh.elem_gid[e];
                if (cut_gids.contains(gid) ||
                    std::find(input.cut.void_elem.begin(),
                              input.cut.void_elem.end(),
                              static_cast<Local>(e)) != input.cut.void_elem.end())
                    continue;
                const auto node = static_cast<std::size_t>(input.mesh.hex[e * 8]);
                const auto next = static_cast<std::size_t>(input.mesh.hex[e * 8 + 2]);
                const auto cell_area =
                    (static_cast<long double>(input.mesh.vertices[next * 3]) -
                     input.mesh.vertices[node * 3]) *
                    (static_cast<long double>(input.mesh.vertices[next * 3 + 1]) -
                     input.mesh.vertices[node * 3 + 1]);
                const auto k = static_cast<std::size_t>(gid % nz);
                if (k == 0)
                    uncut_area += cell_area;
                uncut_volume += cell_area * (input.mesh.axes[2][k + 1] - input.mesh.axes[2][k]);
            }
            relative(cut_area + uncut_area, expected.at("area").number(), 1e-12L);
            relative(cut_volume + uncut_volume, expected.at("volume").number(), 1e-12L);
            const auto compose_start = Clock::now();
            const auto result = merge_cut_prisms(input.mesh, input.cut);
            std::cout << "FIXTURE_COMPOSE " << name << " seconds="
                      << std::chrono::duration<double>(Clock::now() - compose_start).count()
                      << " RSS_MiB=" << rss_mib() << '\n';
            if (!result) {
                cut_error(result, "prism/no-neighbor");
                std::cout << "FIXTURE " << name << " prism/no-neighbor\n";
            } else {
                relative(result.value().area_after, result.value().area_before, 1e-12L);
                require(result.value().small_fragments_after == 0,
                        "fixture leaves zero small fragments");
                result_bits(result.value(), compose_cut(input, batch));
                std::cout << "FIXTURE " << name << " merged=" << result.value().merged_fragments
                          << '\n';
            }
        });
    cases.finish();
}

void measurement(std::size_t n) {
    std::vector<PrismFragmentInput> in;
    for (std::size_t i = 0; i < n; ++i)
        in.push_back(
            fragment(static_cast<Index>(i),
                     rectangle(static_cast<Real>(i) * .001, static_cast<Real>(i + 1) * .001)));
    const auto start = Clock::now();
    const auto r = success(in);
    const auto seconds = std::chrono::duration<double>(Clock::now() - start).count();
    require(r.small_fragments_after == 0 &&
                r.merged_fragments == static_cast<Index>(n - r.cells.size()),
            "scale counters");
    relative(r.area_after, static_cast<long double>(n) * .001L);
    std::set<Index> ids;
    long double total = 0;
    for (const auto& c : r.cells) {
        for (const auto id : c.source_ids)
            require(ids.insert(id).second, "scale source uniqueness");
        Ring2 ring;
        for (std::size_t i = 0; i < c.vertices.size() / 2; ++i)
            ring.push_back({c.vertices[i][0], c.vertices[i][1]});
        // Hand strip endpoints from provenance, independent of implementation metrics.
        require(std::adjacent_find(c.source_ids.begin(),
                                   c.source_ids.end(),
                                   [](Index a, Index b) { return b != a + 1; }) ==
                    c.source_ids.end(),
                "contiguous scale group");
        const auto want = rectangle(static_cast<Real>(c.source_ids.front()) * .001,
                                    static_cast<Real>(c.source_ids.back() + 1) * .001);
        total += cell(c, want);
    }
    require(ids.size() == n, "scale complete provenance");
    relative(total, static_cast<long double>(n) * .001L);
    const auto rss = rss_mib();
    require(seconds <= 60 && rss <= 256, "scale resource budget");
    std::cout << "SCALE N=" << n << " edges=" << 4 * n << " columns=" << r.cells.size()
              << " merges=" << r.merged_fragments << " seconds=" << seconds << " RSS_MiB=" << rss
              << " T/N=" << seconds / static_cast<double>(n)
              << " RSS_MiB/N=" << rss / static_cast<double>(n) << '\n';
}
void test_robustness() {
    std::size_t combinations = 0;
    for (const Real h : {1e-6, 1e-4, 1e-2})
        for (const Real eta : {1e-6, .001, .009, .010, .011})
            for (const Real thickness : {.01, 1., 10.})
                for (const Real shift : {-10., 0., 10.}) {
                    ++combinations;
                    std::ostringstream description;
                    description << "h=" << h << " eta=" << eta << " thickness/h=" << thickness
                                << " translation/h=" << shift;
                    scenario = description.str();
                    const Real ox = shift * h, oy = -shift * h;
                    Real x = ox + eta * h;
                    // Pick the outward-rounded representation at the exact 1% gate.
                    // This does not alter the strict production comparison.
                    if (eta == .010)
                        while ((static_cast<long double>(x) - ox) *
                                   (static_cast<long double>(oy + h) - oy) /
                                   (static_cast<long double>(h) * h) <
                               .010L)
                            x = std::nextafter(x, std::numeric_limits<Real>::infinity());
                    const std::vector<Real> z{0, h * thickness};
                    const auto a = fragment(10, rectangle(ox, x, oy, oy + h), z);
                    const auto b = fragment(20, rectangle(x, ox + h, oy, oy + h), z);
                    const std::vector strip{a, b};
                    const auto r = success(strip, h);
                    const bool small = eta < .01;
                    counters(r, small ? 1 : 0, small ? 1 : 0, static_cast<long double>(h) * h);
                    require(groups(r) == (small ? std::vector<std::vector<Index>>{{10, 20}}
                                                : std::vector<std::vector<Index>>{{10}, {20}}),
                            "scale threshold groups");
                    long double strip_volume = 0;
                    for (const auto& c : r.cells)
                        strip_volume += cell(c,
                                             small ? rectangle(ox, ox + h, oy, oy + h)
                                                   : (c.aggregate_id == 10 ? a.polygon : b.polygon),
                                             h,
                                             {ox, oy});
                    relative(strip_volume, static_cast<long double>(h) * h * h * thickness);
                    boundary(r, {rectangle(ox, ox + h, oy, oy + h)}, h, {ox, oy});
                    // An L family: the right neighbour occupies only the lower half.
                    const auto leg = fragment(20, rectangle(x, ox + h, oy, oy + h / 2), z);
                    const auto lr = success({a, leg}, h);
                    const Ring2 l{{ox, oy},
                                  {ox + h, oy},
                                  {ox + h, oy + h / 2},
                                  {x, oy + h / 2},
                                  {x, oy + h},
                                  {ox, oy + h}};
                    // Full-height eta strip plus a half-height (1-eta) strip.
                    const auto l_area = static_cast<long double>(h) * h * (1.L + eta) / 2;
                    counters(lr, small ? 1 : 0, small ? 1 : 0, area(l));
                    relative(lr.area_after, l_area);
                    require(groups(lr) == groups(r), "L threshold groups");
                    long double l_volume = 0;
                    for (const auto& c : lr.cells)
                        l_volume +=
                            cell(c,
                                 small ? l : (c.aggregate_id == 10 ? a.polygon : leg.polygon),
                                 h,
                                 {ox, oy});
                    relative(l_volume, l_area * h * thickness);
                    boundary(lr, {l}, h, {ox, oy});
                    for (int variant = 1; variant <= 3; ++variant) {
                        equivalent(r, success(permuted(strip, variant), h), h, {ox, oy});
                        equivalent(lr, success(permuted({a, leg}, variant), h), h, {ox, oy});
                    }
                    if (small) {
                        error({a}, "prism/no-neighbor", h);
                        for (auto other : {b, leg}) {
                            ++other.material_id;
                            error({a, other}, "prism/no-neighbor", h);
                        }
                    }
                }
    require(combinations == 135, "complete scale/eta/thickness/translation product");
    scenario.clear();
    std::cout << "ROBUSTNESS combinations=" << combinations << " families=2 permutations=3\n";
    for (const int n : {16, 64, 256, 1024}) {
        std::cout.flush();
        const auto pid = fork();
        require(pid >= 0, "fork measurement");
        if (pid == 0) {
            const auto count = std::to_string(n);
            execl(executable.c_str(),
                  executable.c_str(),
                  "--measure",
                  count.c_str(),
                  static_cast<char*>(nullptr));
            _exit(127);
        }
        int status = 0;
        require(waitpid(pid, &status, 0) == pid, "wait measurement");
        require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "measurement child failed");
    }
}
} // namespace

int main(int argc, char** argv) {
    const auto start = Clock::now();
    try {
#ifdef CHIPCAE_ENABLE_KOKKOS
        Kokkos::ScopeGuard guard(argc, argv);
#endif
        executable = std::filesystem::absolute(argv[0]).string();
        std::cout << std::setprecision(12);
        require(argc >= 2, "expected case argument");
        if (std::string(argv[1]) == "--measure") {
            require(argc == 3, "measurement count");
            measurement(static_cast<std::size_t>(std::stoul(argv[2])));
        } else {
            const std::map<std::string, void (*)()> cases{
                {"export", test_export},
                {"merge_threshold", test_threshold},
                {"merge_priority", test_priority},
                {"merge_layer_guard", test_layer_guard},
                {"merge_topology", test_topology},
                {"merge_invalid", test_invalid},
                {"merge_conservation", test_conservation},
                {"merge_contract_fixture", test_fixture},
                {"merge_robustness", test_robustness},
                {"from_cut_line", test_from_cut_line},
                {"from_cut_slant", test_from_cut_slant},
                {"from_cut_noop", test_from_cut_noop},
                {"from_cut_invalid", test_from_cut_invalid},
                {"from_cut_determinism", test_from_cut_determinism},
                {"from_cut_fixture", test_from_cut_fixture}};
            cases.at(argv[1])();
        }
        const auto seconds = std::chrono::duration<double>(Clock::now() - start).count();
        const auto rss = rss_mib();
        std::cout << "PROCESS " << argv[1] << " seconds=" << seconds << " RSS_MiB=" << rss << '\n';
        require(seconds <= 60 && rss <= 256, "process resource budget");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << " " << scenario << '\n';
        if (argc >= 2 && std::string(argv[1]).starts_with("from_cut_"))
            std::cout << "PROCESS " << argv[1]
                      << " seconds=" << std::chrono::duration<double>(Clock::now() - start).count()
                      << " RSS_MiB=" << rss_mib() << '\n';
        return 1;
    }
}
