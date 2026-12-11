#include "prism_cells.hpp"

#include "chipcae/mesh/background/tensor_grid.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <tuple>
#include <utility>

namespace chipcae::mesh::cut::detail {
namespace {
constexpr auto none = std::numeric_limits<std::size_t>::max();
constexpr Real threshold = .01;
Error input(const char* why) {
    return {"prism/input", why};
}
Error topology(const char* why) {
    return {"prism/topology", why};
}
long double orient(Point2 a, Point2 b, Point2 p) {
    return (static_cast<long double>(b[0]) - a[0]) * (static_cast<long double>(p[1]) - a[1]) -
           (static_cast<long double>(b[1]) - a[1]) * (static_cast<long double>(p[0]) - a[0]);
}
long double length(Point2 a, Point2 b) {
    return std::hypot(static_cast<long double>(b[0]) - a[0], static_cast<long double>(b[1]) - a[1]);
}
long double signed_area(const Ring2& ring) {
    long double twice = 0;
    for (std::size_t i = 1; i + 1 < ring.size(); ++i)
        twice += orient(ring[0], ring[i], ring[i + 1]);
    return twice / 2;
}
bool representable(long double x) {
    return std::isfinite(x) && x > 0 && x <= std::numeric_limits<Real>::max() &&
           static_cast<Real>(x) > 0;
}
struct Box {
    long double x0, x1, y0, y1;
};
Box bounds(Point2 a, Point2 b) {
    return {std::min(a[0], b[0]), std::max(a[0], b[0]), std::min(a[1], b[1]), std::max(a[1], b[1])};
}
Box combine(Box a, Box b) {
    return {std::min(a.x0, b.x0), std::max(a.x1, b.x1), std::min(a.y0, b.y0), std::max(a.y1, b.y1)};
}
Box bounds(const Ring2& ring) {
    auto b = bounds(ring[0], ring[0]);
    for (const auto& p : ring)
        b = combine(b, bounds(p, p));
    return b;
}
bool intersects(Box a, Box b, long double tol = 0) {
    return a.x0 <= b.x1 + tol && b.x0 <= a.x1 + tol && a.y0 <= b.y1 + tol && b.y0 <= a.y1 + tol;
}
long double perimeter(Box b) {
    return (b.x1 - b.x0) + (b.y1 - b.y0);
}

// Dynamic AABB hierarchy: only changed aggregates' edge entries are replaced.
// Node recycling bounds storage by the maximum live index size.
class SpatialIndex {
    struct Node {
        Box box{};
        std::size_t parent = none, left = none, right = none, item = none;
        int height = 0;
    };
    std::vector<Node> nodes;
    std::vector<std::size_t> free;
    std::size_t root = none;
    std::size_t allocate(Node n) {
        if (free.empty()) {
            nodes.push_back(n);
            return nodes.size() - 1;
        }
        const auto id = free.back();
        free.pop_back();
        nodes[id] = n;
        return id;
    }
    void recalc(std::size_t i) {
        auto& n = nodes[i];
        n.box = combine(nodes[n.left].box, nodes[n.right].box);
        n.height = 1 + std::max(nodes[n.left].height, nodes[n.right].height);
    }
    void replace(std::size_t old, std::size_t next) {
        const auto parent = nodes[old].parent;
        if (parent == none)
            root = next;
        else if (nodes[parent].left == old)
            nodes[parent].left = next;
        else
            nodes[parent].right = next;
        nodes[next].parent = parent;
    }
    // Rotations prevent repeated strip unions from degenerating the hierarchy.
    std::size_t balance(std::size_t a) {
        if (nodes[a].height < 2)
            return a;
        const auto b = nodes[a].left, c = nodes[a].right;
        if (nodes[c].height - nodes[b].height > 1) {
            const auto f = nodes[c].left, g = nodes[c].right;
            replace(a, c);
            nodes[c].left = a;
            nodes[a].parent = c;
            if (nodes[f].height > nodes[g].height) {
                nodes[c].right = f;
                nodes[a].right = g;
                nodes[g].parent = a;
            } else {
                nodes[c].right = g;
                nodes[a].right = f;
                nodes[f].parent = a;
            }
            recalc(a);
            recalc(c);
            return c;
        }
        if (nodes[b].height - nodes[c].height > 1) {
            const auto d = nodes[b].left, e = nodes[b].right;
            replace(a, b);
            nodes[b].right = a;
            nodes[a].parent = b;
            if (nodes[d].height > nodes[e].height) {
                nodes[b].left = d;
                nodes[a].left = e;
                nodes[e].parent = a;
            } else {
                nodes[b].left = e;
                nodes[a].left = d;
                nodes[d].parent = a;
            }
            recalc(a);
            recalc(b);
            return b;
        }
        return a;
    }
    void refit(std::size_t i) {
        while (i != none) {
            recalc(i);
            i = nodes[balance(i)].parent;
        }
    }

public:
    std::size_t insert(Box box, std::size_t item) {
        const auto leaf = allocate({box, none, none, none, item, 0});
        if (root == none) {
            root = leaf;
            return leaf;
        }
        auto sibling = root;
        while (nodes[sibling].left != none) {
            const auto left = nodes[sibling].left, right = nodes[sibling].right;
            const auto cost = [&](std::size_t n) {
                return perimeter(combine(nodes[n].box, box)) - perimeter(nodes[n].box);
            };
            sibling = cost(left) <= cost(right) ? left : right;
        }
        const auto parent = allocate(
            {combine(nodes[sibling].box, box), nodes[sibling].parent, sibling, leaf, none, 1});
        replace(sibling, parent);
        nodes[sibling].parent = nodes[leaf].parent = parent;
        refit(parent);
        return leaf;
    }
    void erase(std::size_t leaf) {
        if (leaf == root)
            root = none;
        else {
            const auto parent = nodes[leaf].parent;
            const auto sibling =
                nodes[parent].left == leaf ? nodes[parent].right : nodes[parent].left;
            replace(parent, sibling);
            refit(nodes[sibling].parent);
            free.push_back(parent);
        }
        free.push_back(leaf);
    }
    template <class F>
    void query(Box box, long double tol, F visit) const {
        std::vector<std::size_t> stack;
        if (root != none)
            stack.push_back(root);
        while (!stack.empty()) {
            const auto id = stack.back();
            stack.pop_back();
            const auto& n = nodes[id];
            if (!intersects(n.box, box, tol))
                continue;
            if (n.left == none)
                visit(n.item);
            else {
                stack.push_back(n.right);
                stack.push_back(n.left);
            }
        }
    }
};
bool on_segment(Point2 a, Point2 b, Point2 p) {
    return orient(a, b, p) == 0 && p[0] >= std::min(a[0], b[0]) && p[0] <= std::max(a[0], b[0]) &&
           p[1] >= std::min(a[1], b[1]) && p[1] <= std::max(a[1], b[1]);
}
bool inside(const Ring2& ring, Point2 p) {
    int winding = 0;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const auto a = ring[i], b = ring[(i + 1) % ring.size()];
        if (on_segment(a, b, p))
            return false;
        if (a[1] <= p[1] && b[1] > p[1] && orient(a, b, p) > 0)
            ++winding;
        if (b[1] <= p[1] && a[1] > p[1] && orient(a, b, p) < 0)
            --winding;
    }
    return winding != 0;
}
// Keep the query midpoint symbolic. Rounding it to Point2 can move a point on a
// common diagonal into one triangle and falsely classify adjacency as overlap.
// Orientation and interval comparisons are linear in the query coordinates.
bool inside_midpoint(const Ring2& ring, Point2 p, Point2 q) {
    const auto relative = [&](std::size_t d, Real bound) {
        return (static_cast<long double>(p[d]) - bound) + (static_cast<long double>(q[d]) - bound);
    };
    int winding = 0;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const auto a = ring[i], b = ring[(i + 1) % ring.size()];
        const auto side = orient(a, b, p) + orient(a, b, q);
        if (side == 0 && relative(0, std::min(a[0], b[0])) >= 0 &&
            relative(0, std::max(a[0], b[0])) <= 0 && relative(1, std::min(a[1], b[1])) >= 0 &&
            relative(1, std::max(a[1], b[1])) <= 0)
            return false;
        const auto ay = relative(1, a[1]), by = relative(1, b[1]);
        if (ay >= 0 && by < 0 && side > 0)
            ++winding;
        if (by >= 0 && ay < 0 && side < 0)
            --winding;
    }
    return winding != 0;
}
bool opposite(long double a, long double b) {
    return (a < 0 && b > 0) || (b < 0 && a > 0);
}
bool overlap(const Ring2& a, const Ring2& b) {
    // Raw rings are checked before endpoint reconciliation and may have either
    // winding. Equal boundary directions imply overlapping interiors only when
    // the two windings agree.
    const bool same_winding = (signed_area(a) > 0) == (signed_area(b) > 0);
    for (const auto& p : a)
        if (inside(b, p))
            return true;
    for (const auto& p : b)
        if (inside(a, p))
            return true;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto p = a[i], q = a[(i + 1) % a.size()];
        std::vector<Point2> cuts{p, q};
        for (std::size_t j = 0; j < b.size(); ++j) {
            const auto r = b[j], s = b[(j + 1) % b.size()];
            if (!intersects(bounds(p, q), bounds(r, s)))
                continue;
            const auto pr = orient(p, q, r), ps = orient(p, q, s);
            const auto rp = orient(r, s, p), rq = orient(r, s, q);
            if (opposite(pr, ps) && opposite(rp, rq))
                return true;
            if (pr == 0 && ps == 0) {
                const auto d = (static_cast<long double>(q[0]) - p[0]) *
                                   (static_cast<long double>(s[0]) - r[0]) +
                               (static_cast<long double>(q[1]) - p[1]) *
                                   (static_cast<long double>(s[1]) - r[1]);
                const bool positive_length =
                    p[0] != q[0] ? std::max(std::min(p[0], q[0]), std::min(r[0], s[0])) <
                                       std::min(std::max(p[0], q[0]), std::max(r[0], s[0]))
                                 : std::max(std::min(p[1], q[1]), std::min(r[1], s[1])) <
                                       std::min(std::max(p[1], q[1]), std::max(r[1], s[1]));
                // Detect coincidence even without an interior vertex.
                if (d != 0 && (d > 0) == same_winding && positive_length)
                    return true;
            }
            if (on_segment(p, q, r))
                cuts.push_back(r);
            if (on_segment(p, q, s))
                cuts.push_back(s);
        }
        std::sort(cuts.begin(), cuts.end());
        for (std::size_t k = 1; k < cuts.size(); ++k) {
            if (inside_midpoint(b, cuts[k - 1], cuts[k]))
                return true;
        }
    }
    return false;
}
struct Aggregate {
    Ring2 ring;
    std::vector<Real> z;
    std::vector<Index> sources, parents;
    Local body, material, layer;
    Real area = 0, eta = 0;
    std::size_t version = 0;
    bool active = true;
    std::vector<std::size_t> edges;
};
bool compatible(const Aggregate& a, const Aggregate& b) {
    if (a.body != b.body || a.material != b.material || a.layer != b.layer ||
        a.z.size() != b.z.size())
        return false;
    for (std::size_t i = 0; i < a.z.size(); ++i)
        if (std::bit_cast<std::uint64_t>(a.z[i]) != std::bit_cast<std::uint64_t>(b.z[i]))
            return false;
    return true;
}
bool metrics(Aggregate& a, long double reference_area) {
    const auto value = signed_area(a.ring);
    if (!representable(value))
        return false;
    a.area = static_cast<Real>(value);
    const auto eta = static_cast<long double>(a.area) / reference_area;
    if (!representable(eta))
        return false;
    a.eta = static_cast<Real>(eta);
    for (std::size_t i = 1; i < a.z.size(); ++i) {
        const auto dz = static_cast<long double>(a.z[i]) - a.z[i - 1];
        if (!representable(dz) || !representable(value * dz))
            return false;
    }
    return true;
}
bool overlaps(const std::vector<Aggregate>& aggregates) {
    SpatialIndex polygons;
    for (std::size_t i = 0; i < aggregates.size(); ++i) {
        const auto box = bounds(aggregates[i].ring);
        bool found = false;
        polygons.query(box, 0, [&](std::size_t j) {
            if (aggregates[i].layer == aggregates[j].layer &&
                overlap(aggregates[i].ring, aggregates[j].ring))
                found = true;
        });
        if (found)
            return true;
        polygons.insert(box, i);
    }
    return false;
}
// Sorted, greedy representatives avoid both order dependence and transitive snapping.
void reconcile(std::vector<Aggregate>& aggregates, Real tol) {
    std::vector<Point2> points;
    for (auto& a : aggregates)
        for (auto& p : a.ring) {
            for (auto& x : p)
                if (x == 0)
                    x = 0;
            points.push_back(p);
        }
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    std::vector<Point2> representatives;
    std::map<Point2, Point2> mapped;
    SpatialIndex index;
    for (const auto& p : points) {
        auto best = none;
        index.query(bounds(p, p), tol, [&](std::size_t i) {
            if (length(p, representatives[i]) <= tol &&
                (best == none || representatives[i] < representatives[best]))
                best = i;
        });
        if (best == none) {
            best = representatives.size();
            representatives.push_back(p);
            index.insert(bounds(p, p), best);
        }
        mapped.emplace(p, representatives[best]);
    }
    for (auto& a : aggregates)
        for (auto& p : a.ring)
            p = mapped.at(p);
}
struct Edge {
    Point2 from, to;
    std::size_t owner, leaf;
};
long double shared(Point2 a, Point2 b, Point2 c, Point2 d, Real tol) {
    const auto ab = length(a, b), cd = length(c, d);
    if (ab <= tol || cd <= tol || std::abs(orient(a, b, c)) > tol * ab ||
        std::abs(orient(a, b, d)) > tol * ab || std::abs(orient(c, d, a)) > tol * cd ||
        std::abs(orient(c, d, b)) > tol * cd)
        return 0;
    const long double dx = static_cast<long double>(b[0]) - a[0];
    const long double dy = static_cast<long double>(b[1]) - a[1];
    const long double ex = static_cast<long double>(d[0]) - c[0];
    const long double ey = static_cast<long double>(d[1]) - c[1];
    if (dx * ex + dy * ey >= 0)
        return 0;
    const auto project = [&](Point2 p) {
        return ((static_cast<long double>(p[0]) - a[0]) * dx +
                (static_cast<long double>(p[1]) - a[1]) * dy) /
               ab;
    };
    const auto u = project(c), v = project(d);
    const auto result = std::min(ab, std::max(u, v)) - std::max(0.L, std::min(u, v));
    return result > tol ? result : 0;
}
// Subdivide using both rings' endpoints, then cancel reverse directed subedges.
// Near interior contacts use the stable endpoint, without projected coordinates.
std::optional<Ring2> unite(const Ring2& a, const Ring2& b, Real tol) {
    std::vector<Point2> points = a;
    points.insert(points.end(), b.begin(), b.end());
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    std::map<std::pair<Point2, Point2>, int> boundary;
    const auto append = [&](const Ring2& ring) {
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const auto p = ring[i], q = ring[(i + 1) % ring.size()];
            const auto len = length(p, q);
            const long double dx = static_cast<long double>(q[0]) - p[0];
            const long double dy = static_cast<long double>(q[1]) - p[1];
            std::vector<std::pair<long double, Point2>> split{{0, p}, {1, q}};
            for (const auto& v : points) {
                const auto t = ((static_cast<long double>(v[0]) - p[0]) * dx +
                                (static_cast<long double>(v[1]) - p[1]) * dy) /
                               (len * len);
                if (t > 0 && t < 1 && std::abs(orient(p, q, v)) <= tol * len)
                    split.emplace_back(t, v);
            }
            std::sort(split.begin(), split.end());
            for (std::size_t j = 1; j < split.size(); ++j) {
                const auto from = split[j - 1].second, to = split[j].second;
                if (from == to)
                    continue;
                const auto reverse = boundary.find({to, from});
                if (reverse != boundary.end()) {
                    if (--reverse->second == 0)
                        boundary.erase(reverse);
                } else
                    ++boundary[{from, to}];
            }
        }
    };
    append(a);
    append(b);
    if (boundary.size() < 3)
        return std::nullopt;
    std::map<Point2, Point2> next;
    std::set<Point2> incoming;
    for (const auto& [edge, count] : boundary)
        if (count != 1 || !next.emplace(edge.first, edge.second).second ||
            !incoming.insert(edge.second).second)
            return std::nullopt;
    Ring2 ring;
    auto v = next.begin()->first;
    const auto start = v;
    do {
        ring.push_back(v);
        const auto it = next.find(v);
        if (it == next.end() || ring.size() > boundary.size())
            return std::nullopt;
        v = it->second;
    } while (v != start);
    if (ring.size() != boundary.size() || signed_area(ring) <= 0 || check_simple(ring))
        return std::nullopt;
    auto normalized = normalize_ring(ring);
    if (!normalized || check_simple(normalized.value()) || signed_area(normalized.value()) <= 0)
        return std::nullopt;
    return std::move(normalized.value());
}
template <class T>
void append_unique(std::vector<T>& a, const std::vector<T>& b) {
    a.insert(a.end(), b.begin(), b.end());
    std::sort(a.begin(), a.end());
    a.erase(std::unique(a.begin(), a.end()), a.end());
}
struct Pending {
    Real eta;
    Index minimum;
    std::size_t owner, version;
    bool operator>(const Pending& b) const {
        return std::tie(eta, minimum, owner, version) >
               std::tie(b.eta, b.minimum, b.owner, b.version);
    }
};
} // namespace

Expected<PrismMergeResult> merge_and_extrude_prisms(std::span<const PrismFragmentInput> fragments,
                                                    Real h_f) {
    if (!std::isfinite(h_f) || h_f <= 0)
        return input("h_f must be finite and positive");
    PrismMergeResult result{};
    if (fragments.empty())
        return result;
    if (fragments.size() > static_cast<std::size_t>(std::numeric_limits<Index>::max()))
        return input("fragment count exceeds Index");
    const auto reference_area = static_cast<long double>(h_f) * h_f;
    if (!std::isfinite(reference_area) || reference_area <= 0)
        return input("unrepresentable nominal area");
    const auto tol = GridOptions{}.snap_tol;
    std::vector<Aggregate> aggregates;
    std::set<Index> ids;
    std::set<Real> heights;
    for (const auto& f : fragments) {
        if (!ids.insert(f.fragment_id).second)
            return input("duplicate fragment_id");
        if (f.z_breaks.size() < 2)
            return input("at least two z breaks required");
        auto z = f.z_breaks;
        for (std::size_t i = 0; i < z.size(); ++i) {
            if (!std::isfinite(z[i]) || (i > 0 && z[i] <= z[i - 1]))
                return input("z breaks must be finite and strictly increasing");
            if (z[i] == 0)
                z[i] = 0;
            heights.insert(z[i]);
        }
        if (f.polygon.size() < 3 ||
            !std::all_of(f.polygon.begin(), f.polygon.end(), [](const auto& p) {
                return std::isfinite(p[0]) && std::isfinite(p[1]);
            }))
            return input("polygon requires at least three finite endpoints");
        Aggregate a{f.polygon,
                    std::move(z),
                    {f.fragment_id},
                    {f.parent_elem_gid},
                    f.body,
                    f.material_id,
                    f.layer_id,
                    0,
                    0,
                    0,
                    true,
                    {}};
        aggregates.push_back(std::move(a));
    }
    // Keep z values exactly as supplied (apart from signed zero). Distinct
    // heights must be separated globally, including across incompatible tables,
    // so nearby extruded vertices can never differ only in their z bits.
    for (auto previous = heights.begin(), current = std::next(previous); current != heights.end();
         previous = current++)
        if (static_cast<long double>(*current) - *previous <= tol)
            return input("distinct z breaks must be farther apart than snap_tol");
    std::sort(aggregates.begin(), aggregates.end(), [](const auto& a, const auto& b) {
        return a.sources[0] < b.sources[0];
    });
    // Same layer means layer_id regardless of body/material/z table. Check before
    // snapping too: a positive overlap must not disappear in endpoint cleanup.
    if (overlaps(aggregates))
        return input("positive-area overlap in the same layer");
    reconcile(aggregates, tol);
    long double total_before = 0;
    for (auto& a : aggregates) {
        // Every raw endpoint must participate in reconciliation, including
        // endpoints that normalization will subsequently remove as collinear.
        if (zero_area_nonsimple(a.ring))
            return input("self-intersecting zero-area polygon");
        auto normalized = normalize_ring(a.ring);
        if (!normalized || check_simple(normalized.value()))
            return input("endpoint reconciliation invalidated polygon");
        a.ring = std::move(normalized.value());
        if (!metrics(a, reference_area))
            return input("unrepresentable reconciled metrics");
        total_before += a.area;
        result.small_fragments_before += a.eta < threshold;
    }
    if (!representable(total_before))
        return input("unrepresentable total input area");
    result.area_before = static_cast<Real>(total_before);
    if (overlaps(aggregates))
        return input("endpoint reconciliation created overlap");
    SpatialIndex edge_index;
    std::vector<Edge> edges;
    std::vector<std::size_t> free_edges;
    const auto add_edges = [&](std::size_t owner) {
        auto& a = aggregates[owner];
        for (std::size_t i = 0; i < a.ring.size(); ++i) {
            std::size_t id;
            if (free_edges.empty()) {
                id = edges.size();
                edges.push_back({});
            } else {
                id = free_edges.back();
                free_edges.pop_back();
            }
            const auto from = a.ring[i], to = a.ring[(i + 1) % a.ring.size()];
            const auto leaf = edge_index.insert(bounds(from, to), id);
            edges[id] = {from, to, owner, leaf};
            a.edges.push_back(id);
        }
    };
    const auto remove_edges = [&](std::size_t owner) {
        for (const auto id : aggregates[owner].edges) {
            edge_index.erase(edges[id].leaf);
            free_edges.push_back(id);
        }
        aggregates[owner].edges.clear();
    };
    const auto neighbors = [&](std::size_t owner) {
        std::map<std::size_t, long double> lengths;
        for (const auto id : aggregates[owner].edges) {
            const auto& e = edges[id];
            edge_index.query(bounds(e.from, e.to), tol, [&](std::size_t other) {
                const auto& f = edges[other];
                if (f.owner == owner || !compatible(aggregates[owner], aggregates[f.owner]))
                    return;
                const auto value = shared(e.from, e.to, f.from, f.to, tol);
                if (value > 0)
                    lengths[f.owner] += value;
            });
        }
        return lengths;
    };
    std::priority_queue<Pending, std::vector<Pending>, std::greater<Pending>> queue;
    const auto enqueue = [&](std::size_t owner) {
        const auto& a = aggregates[owner];
        if (a.active && a.eta < threshold)
            queue.push({a.eta, a.sources[0], owner, a.version});
    };
    for (std::size_t i = 0; i < aggregates.size(); ++i) {
        add_edges(i);
        enqueue(i);
    }
    while (!queue.empty()) {
        const auto pending = queue.top();
        queue.pop();
        auto& a = aggregates[pending.owner];
        if (!a.active || a.version != pending.version || a.eta >= threshold)
            continue;
        const auto adjacent = neighbors(pending.owner);
        std::vector<std::pair<std::size_t, long double>> ranked(adjacent.begin(), adjacent.end());
        std::sort(ranked.begin(), ranked.end(), [&](const auto& left, const auto& right) {
            const auto& l = aggregates[left.first];
            const auto& r = aggregates[right.first];
            if ((l.eta >= threshold) != (r.eta >= threshold))
                return l.eta >= threshold;
            if (left.second != right.second)
                return left.second > right.second;
            return l.sources[0] < r.sources[0];
        });
        bool merged = false;
        for (const auto& [other, contact] : ranked) {
            if (contact <= tol)
                continue;
            auto& b = aggregates[other];
            auto ring = unite(a.ring, b.ring, tol);
            if (!ring)
                continue;
            Aggregate combined = a;
            combined.ring = std::move(*ring);
            combined.edges.clear();
            if (!metrics(combined, reference_area))
                return input("unrepresentable merged metrics");
            append_unique(combined.sources, b.sources);
            append_unique(combined.parents, b.parents);
            ++combined.version;
            remove_edges(pending.owner);
            remove_edges(other);
            const auto retired_version = b.version + 1;
            b = Aggregate{}; // Release absorbed geometry/provenance rather than retaining copies.
            b.active = false;
            b.version = retired_version;
            a = std::move(combined);
            add_edges(pending.owner);
            enqueue(pending.owner);
            // Other entries retain their eta/source order and query current edge
            // ownership when popped, so no stale adjacency can survive a union.
            ++result.merged_fragments;
            merged = true;
            break;
        }
        if (!merged)
            return Error{"prism/no-neighbor", "small footprint has no legal compatible neighbor"};
    }
    long double total_after = 0;
    std::size_t footprint_count = 0, cell_count = 0;
    std::set<Index> final_sources;
    for (const auto& a : aggregates) {
        if (!a.active)
            continue;
        ++footprint_count;
        if (a.eta < threshold)
            ++result.small_fragments_after;
        if (a.ring.size() < 3 || check_simple(a.ring) || signed_area(a.ring) <= 0)
            return topology("invalid final footprint");
        for (const auto id : a.sources)
            if (!final_sources.insert(id).second)
                return topology("duplicate final source identity");
        total_after += a.area;
        const auto count = a.z.size() - 1;
        const auto limit = static_cast<std::size_t>(std::numeric_limits<Index>::max());
        if (count > limit - cell_count)
            return input("cell count exceeds Index");
        cell_count += count;
        if (a.ring.size() > static_cast<std::size_t>(std::numeric_limits<Local>::max()) / 2)
            return input("prism vertex/face counts exceed Local");
    }
    if (result.small_fragments_after != 0 || final_sources != ids ||
        fragments.size() - footprint_count != static_cast<std::size_t>(result.merged_fragments) ||
        !representable(total_after))
        return topology("final count, source or area invariant failed");
    result.area_after = static_cast<Real>(total_after);
    result.cells.reserve(cell_count);
    for (const auto& a : aggregates) {
        if (!a.active)
            continue;
        const auto n = a.ring.size();
        for (std::size_t k = 1; k < a.z.size(); ++k) {
            MergedPrismCell c{a.sources[0],
                              a.sources,
                              a.parents,
                              a.body,
                              a.material,
                              a.layer,
                              a.z[k - 1],
                              a.z[k],
                              a.area,
                              a.eta,
                              {},
                              {}};
            c.vertices.reserve(2 * n);
            for (const auto z : {c.z0, c.z1})
                for (const auto& p : a.ring)
                    c.vertices.push_back({p[0], p[1], z});
            std::vector<Local> bottom, top;
            for (std::size_t i = 0; i < n; ++i) {
                bottom.push_back(static_cast<Local>(n - i - 1));
                top.push_back(static_cast<Local>(n + i));
            }
            c.faces.push_back(std::move(bottom));
            c.faces.push_back(std::move(top));
            for (std::size_t i = 0; i < n; ++i) {
                const auto j = (i + 1) % n;
                c.faces.push_back({static_cast<Local>(i),
                                   static_cast<Local>(j),
                                   static_cast<Local>(j + n),
                                   static_cast<Local>(i + n)});
            }
            result.cells.push_back(std::move(c));
        }
    }
    std::sort(result.cells.begin(), result.cells.end(), [](const auto& a, const auto& b) {
        return std::tie(a.layer_id, a.aggregate_id, a.z0) <
               std::tie(b.layer_id, b.aggregate_id, b.z0);
    });
    return result;
}
// TEST-FIRST stubs only: deliberately fail acceptance until the adapter exists.
Expected<PrismFragmentBatch> prism_fragments_from_cut(const HexMeshArrays&, const CutLayerArrays&) {
    return Error{"prism/unimplemented", "test-first: production-cut adapter is not implemented"};
}
Expected<PrismMergeResult> merge_cut_prisms(const HexMeshArrays&, const CutLayerArrays&) {
    return Error{"prism/unimplemented",
                 "test-first: production-cut composition is not implemented"};
}
} // namespace chipcae::mesh::cut::detail
