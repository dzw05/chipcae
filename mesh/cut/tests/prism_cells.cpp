#include "prism_cells.hpp"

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
        executable = std::filesystem::absolute(argv[0]).string();
        std::cout << std::setprecision(12);
        require(argc >= 2, "expected case argument");
        if (std::string(argv[1]) == "--measure") {
            require(argc == 3, "measurement count");
            measurement(static_cast<std::size_t>(std::stoul(argv[2])));
        } else {
            const std::map<std::string, void (*)()> cases{{"export", test_export},
                                                          {"merge_threshold", test_threshold},
                                                          {"merge_priority", test_priority},
                                                          {"merge_layer_guard", test_layer_guard},
                                                          {"merge_topology", test_topology},
                                                          {"merge_invalid", test_invalid},
                                                          {"merge_conservation", test_conservation},
                                                          {"merge_contract_fixture", test_fixture},
                                                          {"merge_robustness", test_robustness}};
            cases.at(argv[1])();
        }
        const auto seconds = std::chrono::duration<double>(Clock::now() - start).count();
        const auto rss = rss_mib();
        std::cout << "PROCESS " << argv[1] << " seconds=" << seconds << " RSS_MiB=" << rss << '\n';
        require(seconds <= 60 && rss <= 256, "process resource budget");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << " " << scenario << '\n';
        return 1;
    }
}
