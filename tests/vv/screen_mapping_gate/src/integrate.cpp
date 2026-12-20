// SPDX-License-Identifier: Apache-2.0
#include "geometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>

namespace screen_mapping_gate::detail {
namespace {
using I = std::int64_t;
I add(I a, I b) {
    I v;
    if (__builtin_add_overflow(a, b, &v))
        throw std::overflow_error("rational addition overflow");
    return v;
}
I mul(I a, I b) {
    I v;
    if (__builtin_mul_overflow(a, b, &v))
        throw std::overflow_error("rational multiplication overflow");
    return v;
}
struct Q {
    I n{}, d{1};
    Q(I a = 0, I b = 1) : n(a), d(b) {
        if (d == 0 || n == std::numeric_limits<I>::min() || d == std::numeric_limits<I>::min())
            throw std::overflow_error("rational range");
        if (d < 0) {
            n = -n;
            d = -d;
        }
        const I g = std::gcd(n, d);
        n /= g;
        d /= g;
    }
    double real() const { return static_cast<double>(n) / static_cast<double>(d); }
};
Q operator+(Q a, Q b) {
    const I g = std::gcd(a.d, b.d);
    return {add(mul(a.n, b.d / g), mul(b.n, a.d / g)), mul(a.d / g, b.d)};
}
Q operator-(Q a, Q b) {
    return a + Q(-b.n, b.d);
}
Q operator*(Q a, Q b) {
    I g = std::gcd(a.n, b.d), h = std::gcd(b.n, a.d);
    return {mul(a.n / g, b.n / h), mul(a.d / h, b.d / g)};
}
Q operator/(Q a, Q b) {
    return a * Q(b.d, b.n);
}
bool operator<(Q a, Q b) {
    return mul(a.n, b.d) < mul(b.n, a.d);
}
bool operator==(Q a, Q b) {
    return a.n == b.n && a.d == b.d;
}
bool operator<=(Q a, Q b) {
    return !(b < a);
}
struct Edge {
    Q x0, x1, m, b;
    Q at(Q x) const { return m * x + b; }
};
using Interval = std::pair<Q, Q>;
using Intervals = std::vector<Interval>;
struct Shape {
    std::vector<Edge> outer;
    std::vector<std::vector<Edge>> holes;
};
std::vector<Edge> edges(const std::vector<Point>& ring) {
    std::vector<Edge> out;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        auto a = ring[i], b = ring[(i + 1) % ring.size()];
        if (a.x == b.x)
            continue;
        Q m = (Q(b.y) - Q(a.y)) / (Q(b.x) - Q(a.x));
        out.push_back({Q(std::min(a.x, b.x)), Q(std::max(a.x, b.x)), m, Q(a.y) - m * Q(a.x)});
    }
    return out;
}
Intervals unite(Intervals in) {
    std::sort(in.begin(), in.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    Intervals out;
    for (auto v : in) {
        if (!(v.first < v.second))
            continue;
        if (out.empty() || out.back().second < v.first)
            out.push_back(v);
        else
            out.back().second = std::max(out.back().second, v.second);
    }
    return out;
}
Intervals ring_intervals(const std::vector<Edge>& es, Q x) {
    std::vector<Q> ys;
    for (const auto& e : es)
        if (e.x0 < x && x < e.x1)
            ys.push_back(e.at(x));
    std::sort(ys.begin(), ys.end());
    if (ys.size() % 2)
        throw std::invalid_argument("invalid polygon parity");
    Intervals out;
    for (std::size_t i = 0; i < ys.size(); i += 2)
        out.emplace_back(ys[i], ys[i + 1]);
    return out;
}
Intervals subtract(Intervals in, const Intervals& holes) {
    for (auto h : holes) {
        Intervals next;
        for (auto v : in) {
            if (h.second <= v.first || v.second <= h.first)
                next.push_back(v);
            else {
                if (v.first < h.first)
                    next.emplace_back(v.first, h.first);
                if (h.second < v.second)
                    next.emplace_back(h.second, v.second);
            }
        }
        in = std::move(next);
    }
    return in;
}
struct Sweep {
    std::vector<Shape> shapes;
    std::vector<Q> cuts;
    Q ymin, ymax;
    bool diagonal{}, supported{true};
    Sweep(const LayoutV1& l, std::size_t layer, I x0, I x1, I y0, I y1)
        : cuts{Q(x0), Q(x1)}, ymin(y0), ymax(y1) {
        std::vector<Edge> all;
        const auto append = [&](const std::vector<Point>& ring) {
            for (std::size_t i = 0; i < ring.size(); ++i) {
                auto a = ring[i], b = ring[(i + 1) % ring.size()];
                const Q dx = Q(a.x) - Q(b.x), dy = Q(a.y) - Q(b.y);
                if (dx.n && dy.n) {
                    diagonal = true;
                    if (!(dx == dy) && !(dx == Q(-dy.n, dy.d)))
                        supported = false;
                }
                if (Q(x0) < Q(a.x) && Q(a.x) < Q(x1))
                    cuts.emplace_back(a.x);
            }
        };
        for (const auto& p : l.copper)
            if (p.layer == l.layers[layer].id) {
                append(p.outer);
                Shape s{edges(p.outer), {}};
                for (const auto& h : p.holes) {
                    append(h);
                    s.holes.push_back(edges(h));
                }
                all.insert(all.end(), s.outer.begin(), s.outer.end());
                for (const auto& h : s.holes)
                    all.insert(all.end(), h.begin(), h.end());
                shapes.push_back(std::move(s));
            }
        for (const auto& e : all) {
            if (e.m.n)
                for (Q y : {ymin, ymax}) {
                    Q x = (y - e.b) / e.m;
                    if (Q(x0) < x && x < Q(x1) && e.x0 <= x && x <= e.x1)
                        cuts.push_back(x);
                }
            for (const auto& f : all)
                if (!(e.m == f.m)) {
                    Q x = (f.b - e.b) / (e.m - f.m);
                    if (Q(x0) < x && x < Q(x1) && e.x0 <= x && x <= e.x1 && f.x0 <= x && x <= f.x1)
                        cuts.push_back(x);
                }
        }
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    }
    Intervals at(Q x) const {
        Intervals all;
        for (const auto& s : shapes) {
            auto v = ring_intervals(s.outer, x);
            for (const auto& h : s.holes)
                v = subtract(std::move(v), ring_intervals(h, x));
            for (auto t : v) {
                t.first = std::max(t.first, ymin);
                t.second = std::min(t.second, ymax);
                if (t.first < t.second)
                    all.push_back(t);
            }
        }
        return unite(std::move(all));
    }
    Q integral() const {
        Q sum;
        for (std::size_t i = 1; i < cuts.size(); ++i) {
            Q length;
            for (auto v : at((cuts[i] + cuts[i - 1]) / Q(2)))
                length = length + v.second - v.first;
            sum = sum + length * (cuts[i] - cuts[i - 1]);
        }
        return sum;
    }
};
std::size_t layer_index(const LayoutV1& l, const std::string& id) {
    for (std::size_t i = 0; i < l.layers.size(); ++i)
        if (l.layers[i].id == id)
            return i;
    throw std::invalid_argument("unresolved layer");
}
} // namespace
void validate_polygon(const Polygon& p) {
    const auto ring = [](const std::vector<Point>& r) {
        if (r.size() < 3)
            throw std::invalid_argument("ring requires three vertices");
        Q twice;
        for (std::size_t i = 0; i < r.size(); ++i) {
            auto a = r[i], b = r[(i + 1) % r.size()];
            // Deliberate bounded synthetic domain; subsequent rational operations remain checked.
            for (I v : {a.x, a.y})
                if (v < -1'000'000 || v > 1'000'000)
                    throw std::overflow_error("coordinate exceeds exact synthetic domain");
            twice = twice + Q(a.x) * Q(b.y) - Q(a.y) * Q(b.x);
        }
        if (!twice.n)
            throw std::invalid_argument("zero area ring");
    };
    ring(p.outer);
    for (const auto& h : p.holes)
        ring(h);
}
Area area(const LayoutV1& l, std::size_t layer, I x0, I x1, I y0, I y1) {
    Sweep s(l, layer, x0, x1, y0, y1);
    Area result{s.integral().real(), s.supported, s.diagonal};
    for (const auto& v : l.vias) {
        auto first = layer_index(l, v.first_layer), last = layer_index(l, v.last_layer);
        if (layer < first || layer > last)
            continue;
        const I r = v.outer_radius;
        const I a = add(v.center.x, -r), b = add(v.center.x, r), c = add(v.center.y, -r),
                d = add(v.center.y, r);
        if (b <= x0 || x1 <= a || d <= y0 || y1 <= c)
            continue;
        Sweep box(l, layer, a, b, c, d);
        Q occupied = box.integral(), full = (Q(b) - Q(a)) * (Q(d) - Q(c));
        if (occupied == full)
            continue; // Entire annulus already belongs to planar copper.
        if (occupied.n || a < x0 || x1 < b || c < y0 || y1 < d) {
            result.known = false;
            continue;
        }
        // Multiple intersecting annuli need a separate analytic union implementation.
        for (const auto& w : l.vias)
            if (w.id < v.id && layer_index(l, w.first_layer) <= layer &&
                layer <= layer_index(l, w.last_layer)) {
                const double dx = static_cast<double>(w.center.x) - static_cast<double>(v.center.x),
                             dy = static_cast<double>(w.center.y) - static_cast<double>(v.center.y);
                if (std::hypot(dx, dy) < static_cast<double>(w.outer_radius + r))
                    result.known = false;
            }
        result.value +=
            std::numbers::pi * (Q(r) * Q(r) - Q(v.inner_radius) * Q(v.inner_radius)).real();
    }
    return result;
}
std::optional<bool> contact(const LayoutV1& l, const Via& v, const std::string& layer) {
    I r = v.outer_radius;
    Sweep s(l,
            layer_index(l, layer),
            add(v.center.x, -r),
            add(v.center.x, r),
            add(v.center.y, -r),
            add(v.center.y, r));
    if (!s.supported)
        return {};
    Q a = s.integral();
    if (!a.n)
        return false;
    if (a == Q(4) * Q(r) * Q(r))
        return true;
    return {};
}
std::optional<bool> spanning(const LayoutV1& l, const Bridge& b) {
    if (b.axis != "x" && b.axis != "y")
        throw std::invalid_argument("invalid bridge axis");
    LayoutV1 rotated;
    const LayoutV1* source = &l;
    if (b.axis == "y") {
        rotated = l;
        std::swap(rotated.x, rotated.y);
        for (auto& p : rotated.copper) {
            for (auto& t : p.outer)
                std::swap(t.x, t.y);
            for (auto& h : p.holes)
                for (auto& t : h)
                    std::swap(t.x, t.y);
        }
        source = &rotated;
    }
    const auto& g = *source;
    Sweep s(g, layer_index(g, b.layer), g.x.front(), g.x.back(), g.y.front(), g.y.back());
    if (!s.supported)
        return {};
    // Each slab interval is a graph node. Positive shared cross-section joins adjacent nodes.
    Intervals previous;
    std::vector<bool> reached;
    for (std::size_t i = 1; i < s.cuts.size(); ++i) {
        Q lo = s.cuts[i - 1], hi = s.cuts[i], mid = (lo + hi) / Q(2);
        auto middle = s.at(mid), left = s.at((lo + mid) / Q(2)), right = s.at((mid + hi) / Q(2));
        if (left.size() != middle.size() || right.size() != middle.size())
            return {};
        std::vector<bool> next(middle.size(), false);
        Intervals boundary;
        for (std::size_t j = 0; j < middle.size(); ++j) {
            Interval start{left[j].first * Q(2) - middle[j].first,
                           left[j].second * Q(2) - middle[j].second};
            if (i == 1 && start.first < start.second)
                next[j] = true;
            for (std::size_t k = 0; k < previous.size(); ++k)
                if (reached[k] && std::max(start.first, previous[k].first) <
                                      std::min(start.second, previous[k].second))
                    next[j] = true;
            boundary.emplace_back(right[j].first * Q(2) - middle[j].first,
                                  right[j].second * Q(2) - middle[j].second);
        }
        previous = std::move(boundary);
        reached = std::move(next);
    }
    for (std::size_t i = 0; i < reached.size(); ++i)
        if (reached[i] && previous[i].first < previous[i].second)
            return true;
    return false;
}
} // namespace screen_mapping_gate::detail
