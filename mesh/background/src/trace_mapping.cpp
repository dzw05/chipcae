#include "chipcae/io/file_sha256.hpp"
#include "chipcae/material/copper_laminate.hpp"
#include "chipcae/mesh/background/trace_analysis.hpp"
#include "chipcae/mesh/background/trace_attribution.hpp"
#include "copper_clip.hpp"

#include <algorithm>
#include <bit>
#include <iomanip>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace chipcae::mesh::trace {
namespace {
using copper_detail::Point;
using Wide = long double;
using Path = Clipper2Lib::Path64;

void require(bool valid, const std::string& reason) {
    if (!valid)
        throw std::invalid_argument(reason);
}

using io::file_sha256_detail::Sha256;
std::string hash_bytes(std::string_view bytes) {
    Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.hex_final();
}

// Length-prefixed strings and little-endian 64-bit words. Stream all
// signatures to avoid a second copy of layout or cell data.
class Digest {
    Sha256 hash;

public:
    explicit Digest(std::string_view domain) { add(domain); }
    void word(std::uint64_t value) {
        std::array<unsigned char, 8> bytes{};
        for (auto& byte : bytes) {
            byte = static_cast<unsigned char>(value & 255);
            value >>= 8;
        }
        hash.update(bytes.data(), bytes.size());
    }
    void number(double d) { word(std::bit_cast<std::uint64_t>(d)); }
    void add(std::string_view text) {
        word(text.size());
        hash.update(text.data(), text.size());
    }
    void polygon(const PolysetLayer& p) {
        add(p.name);
        word(p.ring_offsets.size());
        for (auto i : p.ring_offsets)
            word(i);
        word(p.coordinates.size());
        for (auto i : p.coordinates)
            word(i);
    }
    std::string finish() { return hash.hex_final(); }
};

struct Ring {
    Path path;
    std::size_t group;
    bool oblique = false;
    Point low, high;
    std::vector<std::size_t> owners{};
    bool observer = false;
};
struct LayerData {
    double bottom, top, base, metal;
    std::string metal_id;
    std::vector<Ring> rings;
    std::size_t groups = 0;
    bool opening = false;
    void add(const PolysetLayer& shape,
             double dbu,
             bool planar,
             const std::map<std::size_t, std::vector<std::size_t>>& owners = {}) {
        if (shape.coordinates.empty() && shape.ring_offsets == std::vector<std::int64_t>{0})
            return;
        auto paths = copper_detail::native_copper_paths(shape, dbu);
        require(paths.size() + 1 == shape.ring_offsets.size(), "degenerate ring");
        std::size_t ring_index = 0;
        for (auto& path : paths) {
            Ring r{std::move(path), groups, false, {}, {}};
            if (auto it = owners.find(ring_index++); it != owners.end())
                r.owners = it->second;
            auto prev = r.path.back();
            for (const auto& p : r.path) {
                r.oblique |= planar && prev.x != p.x && prev.y != p.y;
                prev = p;
            }
            auto box = Clipper2Lib::GetBounds(r.path);
            require(box.left < box.right && box.top < box.bottom, "degenerate ring");
            r.low = {Wide(box.left), Wide(box.top)};
            r.high = {Wide(box.right), Wide(box.bottom)};
            rings.push_back(std::move(r));
        }
        ++groups;
    }
};

// Give coincident intervals identical DBU endpoints before any floating-point
// clipping. Axis-aligned edges already interpolate a constant coordinate.
using Line = std::array<__int128_t, 3>;
Line line_key(Clipper2Lib::Point64 a, Clipper2Lib::Point64 b) {
    if (a.x > b.x)
        std::swap(a, b);
    // Differences need 65 signed bits. The determinant of two int64 points
    // fits in signed 128 bits and is divisible by the same gcd as dx and dy.
    using Int = __int128_t;
    const Int dx = Int(b.x) - a.x, dy = Int(b.y) - a.y;
    const Int divisor = std::gcd(std::uint64_t(dx), std::uint64_t(dy < 0 ? -dy : dy));
    return {dx / divisor, dy / divisor, (Int(a.x) * b.y - Int(b.x) * a.y) / divisor};
}

void split_shared_edges(std::vector<LayerData>& layers) {
    std::map<Line, std::map<std::int64_t, Clipper2Lib::Point64>> endpoints;
    for (const auto& layer : layers)
        for (const auto& ring : layer.rings) {
            auto a = ring.path.back();
            for (auto b : ring.path) {
                if (a.x != b.x && a.y != b.y) {
                    auto& points = endpoints[line_key(a, b)];
                    points.emplace(a.x, a);
                    points.emplace(b.x, b);
                }
                a = b;
            }
        }
    if (endpoints.empty())
        return;
    for (auto& layer : layers)
        for (auto& ring : layer.rings) {
            Path path;
            path.reserve(ring.path.size());
            auto a = ring.path.back();
            for (auto b : ring.path) {
                if (a.x != b.x && a.y != b.y) {
                    const auto& points = endpoints.at(line_key(a, b));
                    // Only insert points strictly inside this edge, in winding order.
                    const auto start = path.size();
                    auto it = points.upper_bound(std::min(a.x, b.x));
                    for (; it != points.end() && it->first < std::max(a.x, b.x); ++it)
                        path.push_back(it->second);
                    if (a.x > b.x)
                        std::reverse(path.begin() + start, path.end());
                }
                path.push_back(b);
                a = b;
            }
            ring.path = std::move(path);
        }
}

std::vector<LayerData> prepare(const StackModel& stack,
                               const Polyset& poly,
                               const std::vector<Column>& columns,
                               const std::map<std::string, Real>& conductivity,
                               Digest& layout,
                               Digest& phases,
                               const AttributionInput* attribution) {
    require(!stack.layers.empty() && poly.dbu_m > 0 && std::isfinite(poly.dbu_m),
            "invalid stack or DBU");
    layout.add(stack.id);
    layout.number(poly.dbu_m);
    auto k = [&](const std::string& id) {
        auto it = conductivity.find(id);
        require(!id.empty() && it != conductivity.end() && it->second > 0 &&
                    std::isfinite(it->second),
                "invalid conductivity: " + id);
        phases.add(id);
        phases.number(it->second);
        return it->second;
    };
    std::map<std::string, const PolysetLayer*> shapes;
    for (const auto& p : poly.layers)
        require(shapes.emplace(p.name, &p).second, "duplicate polygon layer");
    std::map<std::string, std::map<std::size_t, std::vector<std::size_t>>> ownership;
    if (attribution)
        for (const auto& ref : attribution->rings) {
            auto shape = shapes.find(ref.layer);
            require(shape != shapes.end() && shape->second->ring_offsets.size() > 1 &&
                        ref.ring < shape->second->ring_offsets.size() - 1 &&
                        ref.hole < attribution->holes.size(),
                    "invalid diagnostic ring ownership");
            auto& owners = ownership[ref.layer][ref.ring];
            if (std::find(owners.begin(), owners.end(), ref.hole) == owners.end())
                owners.push_back(ref.hole);
        }
    std::vector<LayerData> layers;
    std::map<std::string, size_t> index;
    double top = 0;
    layout.word(stack.layers.size());
    for (const auto& l : stack.layers) {
        require(!l.name.empty() && index.emplace(l.name, layers.size()).second,
                "duplicate or empty layer name");
        double bottom = top;
        top += l.thickness;
        require(top > bottom && std::isfinite(top), "invalid thickness");
        auto base = k(l.material);
        auto& data = layers.emplace_back(LayerData{bottom, top, base, base, {}, {}, 0});
        layout.add(l.name);
        layout.number(l.thickness);
        layout.add(l.material);
        layout.word(l.copper.has_value());
        if (!l.copper)
            continue;
        const auto& c = *l.copper;
        data.opening = c.role == "opening";
        layout.add(c.role);
        require((c.role == "metal" && (c.orientation == "planar" || c.orientation == "vertical")) ||
                    (data.opening && c.orientation == "planar"),
                "invalid copper role/orientation: " + l.name);
        require(!c.fraction && c.polygons.has_value(),
                "unconfirmed connectivity: polygon geometry required");
        auto found = shapes.find(c.polygons->layer);
        require(found != shapes.end(), "missing polygon layer");
        layout.add(c.orientation);
        layout.add(c.metal);
        layout.polygon(*found->second);
        data.metal_id = c.metal;
        data.metal = k(c.metal);
        data.add(*found->second,
                 poly.dbu_m,
                 !data.opening && c.orientation == "planar",
                 ownership[found->second->name]);
    }
    layout.word(columns.size());
    for (const auto& c : columns) {
        require(index.contains(c.first) && index.contains(c.last), "unknown column endpoint");
        require(!c.section.coordinates.empty(), "empty column");
        layout.word(static_cast<unsigned>(c.feature));
        layout.add(c.first);
        layout.add(c.last);
        layout.add(c.metal);
        layout.polygon(c.section);
        auto [first, last] = std::minmax(index.at(c.first), index.at(c.last));
        double metal = k(c.metal);
        for (auto j = first; j <= last; ++j) {
            auto& data = layers[j];
            require(!data.opening, "column overlaps mask opening layer");
            require(data.metal_id.empty() || data.metal_id == c.metal,
                    "UNSUPPORTED mixed inclusions in one layer");
            data.metal_id = c.metal;
            data.metal = metal;
            data.add(c.section, poly.dbu_m, false);
        }
    }
    if (attribution)
        for (const auto& source : attribution->sources) {
            require(index.contains(source.shape.name) && source.hole < attribution->holes.size(),
                    "invalid diagnostic source ownership");
            auto& data = layers[index.at(source.shape.name)];
            const auto begin = data.rings.size();
            std::map<std::size_t, std::vector<std::size_t>> owners;
            for (std::size_t i = 1; i < source.shape.ring_offsets.size(); ++i)
                owners[i - 1] = {source.hole};
            data.add(source.shape, poly.dbu_m, false, owners);
            for (auto i = begin; i < data.rings.size(); ++i)
                data.rings[i].observer = true;
        }
    split_shared_edges(layers);
    return layers;
}

// One nonempty z-overlap. A ring set uses NonZero winding internally, while
// distinct sets (e.g. pad and plated wall) combine by union, never by addition.
struct Slice {
    const LayerData* data;
    size_t index;
    Wide weight;
    Wide fraction = 0;
    Point straight{};
    Point gap{}, leading{}, trailing{}, strip_gain{};
    // All interior interfaces of a laminate must share a physical tangent.
    Point tangent{};
    bool planar_oblique = false, incompatible = false;
    std::map<std::size_t, Wide> owner_fraction{}, shared_fraction{};
    Wide shared = 0, unowned = 0;

    void observe_edge(Point a, Point b, Point span) {
        Point t{};
        for (size_t d = 0; d < 2; ++d) {
            if (!(std::abs(a[d] - b[d]) > 0) && (a[d] <= 0 || a[d] >= 1))
                return; // clipping boundary
            t[d] = (b[d] - a[d]) * span[d];
        }
        const auto length = std::hypot(t[0], t[1]);
        if (!(length > 0))
            return;
        for (auto& v : t)
            v /= length;
        incompatible |= std::abs(t[0] * tangent[1] - t[1] * tangent[0]) > 1e-12L;
        tangent = t;
    }
};
struct Segment {
    Point a, b;
    size_t slice, group;
    const std::vector<std::size_t>* owners = nullptr;
    bool observer = false;
    Wide at(size_t axis, Wide u) const { return copper_detail::canonical_at(a, b, axis, u); }
};
struct Crossing {
    Wide height;
    const Segment* edge;
};
// Compensate each sum compared by the unconfirmed diagnostic so adding
// subdivision cuts does not require widening the unit-fraction budget.
void accumulate(Wide& sum, Wide& error, Wide term) {
    const Wide corrected = term - error;
    const Wide next = sum + corrected;
    error = (next - sum) - corrected;
    sum = next;
}

struct State {
    int active = 0;
    Wide length = 0, length_error = 0;
    bool gap = false;
    Wide first = 0, last = 0, internal = 0;
    void occupy(Wide lo, Wide hi) {
        if (!(length > 0))
            first = lo;
        else if (lo > last && (!(internal > 0) || lo - last < internal))
            internal = lo - last;
        last = hi;
        accumulate(length, length_error, hi - lo);
    }
};

// Between consecutive projected vertices and edge crossings, the order of
// all boundaries is fixed. Each occupied interval has affine height, hence
// its exact integral is width * (height_left + height_right) / 2.
// A straight channel must have no positive-length gap along the entire line.
Wide sweep(const std::vector<Segment>& edges,
           std::vector<Slice>& slices,
           size_t groups,
           size_t axis,
           bool analyze,
           bool attribute) {
    std::vector<Wide> cuts;
    for (const auto& e : edges)
        cuts.push_back(e.a[axis]);
    for (size_t i = 0; i < edges.size(); ++i) {
        const auto& a = edges[i];
        for (size_t j = 0; j < i; ++j) {
            const auto& b = edges[j];
            const Wide lo =
                std::max(std::min(a.a[axis], a.b[axis]), std::min(b.a[axis], b.b[axis]));
            const Wide hi =
                std::min(std::max(a.a[axis], a.b[axis]), std::max(b.a[axis], b.b[axis]));
            if (!(lo < hi))
                continue;
            const auto l = a.at(axis, lo) - b.at(axis, lo), h = a.at(axis, hi) - b.at(axis, hi);
            if ((l < 0 && h > 0) || (l > 0 && h < 0))
                cuts.push_back(lo + (hi - lo) * l / (l - h));
        }
    }
    std::sort(cuts.begin(), cuts.end());
    std::vector<int> winding(groups);
    std::vector<State> states(slices.size());
    std::vector<Wide> straight_error(slices.size()), fraction_error(slices.size());
    std::vector<Crossing> events;
    // Owner winding is independent from the physical winding. Observe only
    // spans the original sweep actually occupies, retaining shared claims.
    std::vector<std::map<std::size_t, int>> owner_winding;
    if (attribute && axis == 0)
        owner_winding.resize(slices.size());
    Wide common = 0;
    for (size_t i = 1; i < cuts.size(); ++i) {
        const Wide lo = cuts[i - 1], hi = cuts[i], width = hi - lo;
        if (!(width > 0))
            continue;
        events.clear();
        for (const auto& e : edges) {
            if (std::min(e.a[axis], e.b[axis]) <= lo && std::max(e.a[axis], e.b[axis]) >= hi)
                events.push_back({(e.at(axis, lo) + e.at(axis, hi)) / 2, &e});
        }
        std::sort(events.begin(), events.end(), [](auto a, auto b) { return a.height < b.height; });
        std::fill(states.begin(), states.end(), State{});
        Wide previous = 0;
        auto advance = [&](Wide height) {
            if (height <= previous)
                return;
            bool full = true;
            for (auto& state : states) {
                if (state.active)
                    state.occupy(previous, height);
                else {
                    state.gap = true;
                    full = false;
                }
            }
            if (attribute && axis == 0) {
                const Wide area = width * (height - previous);
                for (std::size_t j = 0; j < states.size(); ++j) {
                    if (!states[j].active || slices[j].data->opening)
                        continue;
                    std::size_t owners = 0;
                    for (const auto& [owner, winding] : owner_winding[j])
                        owners += winding != 0;
                    auto& slice = slices[j];
                    if (!owners)
                        slice.unowned += area;
                    if (owners > 1)
                        slice.shared += area;
                    for (const auto& [owner, winding] : owner_winding[j])
                        if (winding) {
                            slice.owner_fraction[owner] += area;
                            if (owners > 1)
                                slice.shared_fraction[owner] += area;
                        }
                }
            }
            if (full)
                common += width * (height - previous);
            previous = height;
        };
        for (auto [height, edge] : events) {
            advance(height);
            auto& count = winding[edge->group];
            auto& active = states[edge->slice].active;
            if (!edge->observer) {
                active -= count != 0;
                count += edge->a[axis] < edge->b[axis] ? 1 : -1;
                active += count != 0;
            }
            if (attribute && axis == 0 && edge->owners)
                for (auto owner : *edge->owners)
                    owner_winding[edge->slice][owner] += edge->a[axis] < edge->b[axis] ? 1 : -1;
        }
        advance(1);
        for (size_t j = 0; j < slices.size(); ++j) {
            if (!states[j].gap)
                accumulate(slices[j].straight[1 - axis], straight_error[j], width);
            if (axis == 0)
                accumulate(slices[j].fraction, fraction_error[j], width * states[j].length);
            const auto& state = states[j];
            auto& slice = slices[j];
            if (!analyze || slice.data->opening || !(state.length > 0))
                continue;
            const auto d = 1 - axis;
            auto record = [](Wide& current, Wide value) {
                if (value > 0 && (!(current > 0) || value < current))
                    current = value;
            };
            record(slice.gap[d], state.internal);
            record(slice.leading[d], state.first);
            record(slice.trailing[d], 1 - state.last);
            const auto& l = *slice.data;
            const Wide f = std::min(state.length, 1.L);
            // Start with the base across the full face, including intervals
            // outside the sweep. Replace each occupied strip by its series k.
            slice.strip_gain[d] += width * (1 / ((1 - f) / l.base + f / l.metal) - l.base);
        }
    }
    return common;
}

// Unit-cell area fractions. Allow four clips and one sweep interpolation
// (six operations each), then averaging and integration. This resolution
// floor applies only to certified channels, never to gaps or copper volume.
constexpr Wide area_eps = std::numeric_limits<Wide>::epsilon();
Wide certified_area(Wide area) {
    return area > 32 * area_eps ? area : 0;
}

struct Coverage {
    bool direction = false;
    Wide vertical = 0;
};
struct Candidate {
    const Ring* ring;
    size_t slice;
};
Coverage clip(Point low,
              Point high,
              const std::vector<Candidate>& candidates,
              std::vector<Slice>& slices,
              bool analyze,
              bool attribute = false) {
    std::vector<Segment> edges;
    std::map<std::pair<size_t, size_t>, size_t> groups;
    Coverage result;
    for (auto [ring, j] : candidates) {
        if (ring->high[0] <= low[0] || ring->low[0] >= high[0])
            continue;
        auto path = copper_detail::clip_ring(ring->path, low, high, true);
        if (path.size() < 3)
            continue;
        for (auto& p : path)
            for (size_t d = 0; d < 2; ++d)
                p[d] = std::clamp(p[d] / (high[d] - low[d]), 0.L, 1.L);
        auto group = groups.emplace(std::pair{j, ring->group}, groups.size()).first->second;
        auto prev = path.back();
        Wide twice = 0;
        for (auto p : path) {
            edges.push_back({prev, p, j, group, &ring->owners, ring->observer});
            if (analyze && !ring->observer)
                slices[j].observe_edge(prev, p, {high[0] - low[0], high[1] - low[1]});
            twice += prev[0] * p[1] - prev[1] * p[0];
            prev = p;
        }
        slices[j].planar_oblique |= ring->oblique && std::abs(twice) > 0;
        result.direction |= slices[j].planar_oblique;
    }
    if (edges.empty())
        return result;
    result.vertical = sweep(edges, slices, groups.size(), 0, analyze, attribute);
    sweep(edges, slices, groups.size(), 1, analyze, false);
    for (auto& s : slices) {
        const Wide f = std::clamp(s.fraction, 0.L, 1.L);
        result.vertical = std::min(result.vertical, f);
        for (auto& width : s.straight)
            width = certified_area(std::min(width, f));
    }
    result.vertical = certified_area(result.vertical);
    return result;
}

// Four subintervals across a break are advisory only. Estimate levels,
// never allocate a patch from an unbounded geometry-to-gap ratio.
void mark(Refinement& result, size_t d, Wide span, Wide gap) {
    if (!(gap > 0))
        return;
    result.axes |= 1 << d;
    Wide subdivisions = 4 * span / gap;
    std::uint8_t level = 1;
    while (subdivisions > 2 + 1e-12L && level < 31) {
        subdivisions /= 2;
        ++level;
    }
    result.level = std::max<std::uint8_t>(result.level, subdivisions > 2 + 1e-12L ? 255 : level);
}

// Carry only the preceding row and column of margins, separately per layer.
// Paired margins are conservative: their transverse positions may differ.
// They are used for escalation only, never to connect or enhance a path.
struct Margins {
    std::vector<Wide> left, below;

    void locate(const std::vector<Slice>& slices,
                size_t x,
                size_t y,
                size_t id,
                const Grid& grid,
                std::vector<Refinement>& flags) {
        const auto nz = grid.z.size() - 1;
        const Wide dx = Wide(grid.x[x]) - grid.x[x - 1], dy = Wide(grid.y[y]) - grid.y[y - 1];
        for (size_t j = 0; j < slices.size(); ++j) {
            const auto& s = slices[j];
            const bool laminate = s.planar_oblique && !s.incompatible;
            for (size_t d = 0; d < 2; ++d) {
                const auto width = d ? dy : dx;
                mark(flags[id], d, std::max(dx, dy), s.gap[d] * width);
                auto& prior = d ? below[(x - 1) * slices.size() + j] : left[j];
                auto pos = d ? y : x;
                const bool present = s.fraction > 0 && !laminate;
                if (pos > 1 && prior >= 0 && present && (prior > 0 || s.leading[d] > 0)) {
                    const auto& axis = d ? grid.y : grid.x;
                    const auto step = d ? nz : (grid.y.size() - 1) * nz;
                    const Wide span = Wide(axis[pos - 1]) - axis[pos - 2];
                    const Wide gap = prior + s.leading[d] * width;
                    if (s.leading[d] > 0)
                        mark(flags[id], d, std::max(dx, dy), gap);
                    if (prior > 0)
                        mark(flags[id - step], d, std::max(span, d ? dx : dy), gap);
                }
                prior = present ? s.trailing[d] * width : -1; // zero means copper at the face
            }
        }
    }
};

// Put certified straight paths in parallel with the series mixture of the
// remaining phases. In z the common column itself has series resistance
// through the different metal layers. No overlap means no parallel term.
struct Equivalent {
    std::array<double, 3> k{};
    double fraction = 0;
    std::uint8_t through = 0;
    bool unconfirmed = false;
    std::optional<Inplane> candidate;
};
Equivalent
mix(const std::vector<Slice>& slices, Wide common, Kind kind, bool correct, bool candidate) {
    Equivalent out;
    Wide upper = 0, resistance = 0, metal_r = 0, phi = 0;
    Point planar{}, rotated{};
    Wide xy = 0;
    bool resolved = false;
    for (const auto& s : slices) {
        const auto& l = *s.data;
        Wide f = std::clamp(s.fraction, 0.L, 1.L);
        if (!l.opening)
            phi += s.weight * f;
        double parallel[3];
        material::copper_laminate_conductivity(l.base, l.metal, static_cast<double>(f), parallel);
        upper += s.weight * parallel[0];
        resistance += s.weight * ((1 - f) / l.base + f / l.metal);
        metal_r += s.weight / l.metal;
        Point local{};
        for (size_t d = 0; d < 2; ++d) {
            const Wide channel = s.straight[d], rest = 1 - channel;
            const Wide series = (1 - f) / l.base + (f - channel) / l.metal;
            local[d] = channel * l.metal + (rest > 0 ? rest * rest / series : 0);
            if (correct && s.gap[d] > 0 && !s.planar_oblique)
                local[d] = l.base + s.strip_gain[d];
            planar[d] += s.weight * local[d];
            if (!l.opening && channel > 0)
                out.through |= 1 << d;
        }
        if (candidate) {
            if (s.planar_oblique && f > 0 && f < 1) {
                const auto [x, y] = s.tangent;
                if (s.incompatible || !(std::abs(x * y) > 0))
                    candidate = false;
                const Wide across = 1 / ((1 - f) / l.base + f / l.metal);
                // Rotate the two laminate eigenvalues in physical x/y.
                const Wide delta = (1 - f) * l.base + f * l.metal - across;
                local = {across + delta * x * x, across + delta * y * y};
                xy += s.weight * delta * x * y;
                resolved = true;
            }
            for (size_t d = 0; d < 2; ++d)
                rotated[d] += s.weight * local[d];
        }
        // Compare two already integrated unit fractions (two roundings each).
        if (!l.opening && f > std::max(s.straight[0], s.straight[1]) + 4 * area_eps)
            out.unconfirmed = true;
    }
    if (common > 0 && !slices.front().data->opening)
        out.through |= 4;
    out.fraction = static_cast<double>(std::clamp(phi, 0.L, 1.L));
    Wide rest_r = 0;
    for (const auto& s : slices) {
        auto f = std::clamp(s.fraction, common, 1.L);
        rest_r += s.weight * ((1 - f) / s.data->base + (f - common) / s.data->metal);
    }
    const Wide vertical =
        common / metal_r + (common < 1 ? (1 - common) * (1 - common) / rest_r : 0);
    const Wide lower = 1 / resistance;
    const std::array<Wide, 3> diag{planar[0], planar[1], vertical};
    for (size_t d = 0; d < 3; ++d) {
        auto value = kind == Kind::scalar ? lower : diag[d];
        if (!(value > 0 && std::isfinite(value) && value >= lower * (1 - 1e-12L) &&
              value <= upper * (1 + 1e-12L)))
            throw std::invalid_argument("Wiener bounds violation");
        out.k[d] = static_cast<double>(std::max(lower, std::min(value, upper)));
        if (!std::isfinite(out.k[d]) || !(out.k[d] > 0))
            throw std::invalid_argument("nonfinite conductivity");
    }
    if (candidate && resolved) {
        Inplane t{double(rotated[0]), double(xy), double(rotated[1]), out.k[2]};
        if (std::isfinite(t.xx) && std::isfinite(t.xy) && std::isfinite(t.yy) &&
            Wide(t.xx) * t.yy > Wide(t.xy) * t.xy)
            out.candidate = t;
    }
    return out;
}

// The grid and DBU are Real inputs even when the projection uses wider arithmetic.
// Two rounded operands and a division cost about 3 half-epsilons. Do not
// choose an integer when that budget could reach both neighbours.
constexpr Wide input_eps = std::numeric_limits<Real>::epsilon();
std::vector<Wide> dbu_axis(const std::vector<Real>& axis, Real dbu) {
    std::vector<Wide> result;
    result.reserve(axis.size());
    for (Real v : axis) {
        const Wide q = Wide(v) / dbu, nearest = std::round(q);
        const Wide tol = 2 * input_eps * std::abs(q);
        const Wide x = tol < .5L && std::abs(q - nearest) <= tol ? nearest : q;
        require(std::isfinite(x) && (result.empty() || x > result.back()), "invalid DBU axis");
        result.push_back(x);
    }
    return result;
}

std::vector<Real> layer_axis(std::vector<Real> axis, const std::vector<LayerData>& layers) {
    for (size_t i = 0; i < axis.size(); ++i) {
        auto& z = axis[i];
        auto it = std::lower_bound(
            layers.begin(), layers.end(), z, [](const LayerData& l, Real v) { return l.top < v; });
        if (it == layers.end() || (it != layers.begin() && z - it->bottom < it->top - z))
            --it;
        // n positive thicknesses, n-1 rounded additions and the grid input.
        const Wide n = 1 + (it - layers.begin());
        if (std::abs(Wide(z) - it->top) <= (n + 1) * input_eps * it->top)
            z = it->top;
        require(!i || z > axis[i - 1], "collapsed layer axis");
    }
    return axis;
}

void project(const std::vector<LayerData>& layers,
             Real dbu,
             Mapping& out,
             Digest& projection,
             Analysis* analysis,
             AttributedMapping* attribution) {
    auto& p = out.projection;
    // Hash and export the original solver grid. Snap only the geometry used for coverage.
    size_t count = 1;
    for (const auto* axis : {&p.grid.x, &p.grid.y, &p.grid.z}) {
        require(axis->size() > 1 &&
                    (axis->size() - 1) <= std::numeric_limits<std::uint32_t>::max() / count,
                "invalid grid size");
        count *= axis->size() - 1;
        projection.word(axis->size());
        for (size_t i = 0; i < axis->size(); ++i) {
            auto v = (*axis)[i];
            require(std::isfinite(v) && (!i || v > (*axis)[i - 1]), "invalid grid axis");
            projection.number(v);
        }
    }
    const auto xs = dbu_axis(p.grid.x, dbu), ys = dbu_axis(p.grid.y, dbu);
    const auto zs = layer_axis(p.grid.z, layers);
    require(zs.front() >= 0 && zs.back() <= layers.back().top, "z outside stack");
    if (analysis)
        analysis->refinement.resize(count);
    p.material.resize(count);
    p.fraction.resize(count);
    p.vertical_fraction.resize(count);
    p.direction.resize(count);
    p.through.resize(count);
    p.unconfirmed.resize(count);
    std::map<std::array<Real, 3>, std::uint32_t> ids;
    std::vector<Wide> volumes(layers.size());
    for (size_t z = 1; z < zs.size(); ++z) {
        std::vector<Slice> active;
        Wide dz = Wide(zs[z]) - zs[z - 1];
        for (size_t i = 0; i < layers.size(); ++i) {
            const auto& layer = layers[i];
            Wide overlap = Wide(std::min(layer.top, zs[z])) - std::max(layer.bottom, zs[z - 1]);
            if (overlap > 0)
                active.push_back({&layer, i, overlap / dz});
        }
        Margins margins;
        if (analysis) {
            margins.left.resize(active.size());
            margins.below.resize((xs.size() - 1) * active.size());
        }
        for (size_t y = 1; y < ys.size(); ++y) {
            const Wide bottom = ys[y - 1], top = ys[y];
            std::vector<Candidate> row;
            for (size_t i = 0; i < active.size(); ++i)
                for (const auto& ring : active[i].data->rings)
                    if (ring.high[1] > bottom && ring.low[1] < top)
                        row.push_back({&ring, i});
            auto slices = active;
            for (size_t x = 1; x < xs.size(); ++x) {
                slices = active;
                auto coverage = clip({xs[x - 1], bottom},
                                     {xs[x], top},
                                     row,
                                     slices,
                                     analysis != nullptr,
                                     attribution != nullptr);
                const auto& grid = p.grid;
                const Wide volume = (Wide(grid.x[x]) - grid.x[x - 1]) *
                                    (Wide(grid.y[y]) - grid.y[y - 1]) *
                                    (Wide(grid.z[z]) - grid.z[z - 1]);
                for (auto& s : slices) {
                    if (!(s.fraction >= 0 && s.fraction <= 1 + 1e-12L))
                        throw std::invalid_argument("invalid copper fraction");
                    // Opening fill conducts but is not metal. A mixed stack
                    // cannot have a through-metal branch across a mask.
                    if (s.data->opening) {
                        if (slices.size() > 1)
                            coverage.vertical = 0;
                        continue;
                    }
                    volumes[s.index] += s.weight * s.fraction * volume;
                }
                const size_t id = ((x - 1) * (ys.size() - 1) + (y - 1)) * (zs.size() - 1) + z - 1;
                if (attribution)
                    for (const auto& slice : slices) {
                        const Wide scale = slice.weight * volume;
                        attribution->shared_m3 += static_cast<Real>(slice.shared * scale);
                        attribution->unowned_m3 += static_cast<Real>(slice.unowned * scale);
                        for (const auto& [owner, area] : slice.owner_fraction) {
                            auto& hole = attribution->holes.at(owner);
                            const Real consumed = static_cast<Real>(area * scale);
                            if (consumed > 0) {
                                hole.cells_m3[id] += consumed;
                                hole.consumed_m3 += consumed;
                            }
                        }
                        for (const auto& [owner, area] : slice.shared_fraction)
                            attribution->holes.at(owner).shared_m3 +=
                                static_cast<Real>(area * scale);
                    }
                if (analysis)
                    margins.locate(slices, x, y, id, p.grid, analysis->refinement);
                const auto cell = mix(slices,
                                      coverage.vertical,
                                      out.kind,
                                      analysis && analysis->strip_correction,
                                      analysis && coverage.direction && out.kind == Kind::diag3);
                if (analysis && cell.candidate)
                    analysis->candidates.emplace(id, *cell.candidate);
                auto [it, inserted] = ids.emplace(cell.k, static_cast<std::uint32_t>(ids.size()));
                if (inserted)
                    out.materials.push_back(cell.k);
                p.material[id] = it->second;
                p.fraction[id] = cell.fraction;
                p.vertical_fraction[id] =
                    slices.front().data->opening ? 0 : static_cast<double>(coverage.vertical);
                p.through[id] = cell.through;
                p.unconfirmed[id] = cell.unconfirmed;
                p.direction[id] = coverage.direction;
                out.direction_count += coverage.direction;
            }
        }
    }
    for (size_t i = 0; i < count; ++i) {
        projection.word(p.material[i]);
        projection.number(p.fraction[i]);
        projection.number(p.vertical_fraction[i]);
        projection.word(p.through[i] | (p.direction[i] << 3) | (p.unconfirmed[i] << 4));
    }
    out.layer_volume.assign(volumes.begin(), volumes.end());
}
Expected<Mapping> build(const StackModel& stack,
                        const Polyset& poly,
                        const std::vector<Column>& columns,
                        const std::map<std::string, Real>& conductivity,
                        const Grid& grid,
                        Kind kind,
                        std::string_view raw_layout,
                        Analysis* analysis,
                        const AttributionInput* ownership = nullptr,
                        AttributedMapping* attribution = nullptr) try {
    require(kind == Kind::scalar || kind == Kind::diag3, "UNSUPPORTED tensor kind");
    require(!analysis || !analysis->strip_correction || kind == Kind::diag3,
            "strip correction requires diag3");
    require(!raw_layout.empty(), "missing original layout");
    Mapping out{};
    out.kind = kind;
    out.projection.grid = grid;
    out.raw_sha256 = hash_bytes(raw_layout);
    Digest layout("trace-layout/1"), phases("trace-material/1"), projection("cc_struct_tpfa/1");
    layout.add(out.raw_sha256);
    auto layers = prepare(stack, poly, columns, conductivity, layout, phases, ownership);
    out.layout_signature = layout.finish();
    phases.add(out.layout_signature);
    phases.word(static_cast<unsigned>(kind));
    if (analysis && analysis->strip_correction)
        phases.add("strip-resistance/1");
    project(layers, poly.dbu_m, out, projection, analysis, attribution);
    for (const auto& tensor : out.materials)
        for (double value : tensor)
            phases.number(value);
    out.material_signature = phases.finish();
    out.projection_signature = projection.finish();
    out.signature =
        hash_bytes("trace-mapping/1" + out.material_signature + out.projection_signature);
    return out;
} catch (const std::invalid_argument& e) {
    return Error{"trace_mapping", e.what()};
}
} // namespace
Expected<Mapping> map_traces(const StackModel& stack,
                             const Polyset& poly,
                             const std::vector<Column>& columns,
                             const std::map<std::string, Real>& conductivity,
                             const Grid& grid,
                             Kind kind,
                             std::string_view raw_layout) {
    return build(stack, poly, columns, conductivity, grid, kind, raw_layout, nullptr);
}
Expected<AttributedMapping> map_traces_attributed(const StackModel& stack,
                                                  const Polyset& poly,
                                                  const std::vector<Column>& columns,
                                                  const std::map<std::string, Real>& conductivity,
                                                  const Grid& grid,
                                                  Kind kind,
                                                  std::string_view raw_layout,
                                                  const AttributionInput& input) {
    AttributedMapping result{};
    result.holes.resize(input.holes.size());
    std::map<std::string, std::size_t> identities;
    for (const auto& hole : input.holes) {
        if (hole.id.empty() ||
            (hole.analytic_union_m3 &&
             (!std::isfinite(*hole.analytic_union_m3) || *hole.analytic_union_m3 < 0)))
            return Error{"trace_mapping", "invalid diagnostic identity or analytic volume"};
        result.repeated_ids += !identities.emplace(hole.id, identities.size()).second;
    }
    std::map<std::tuple<std::string, std::size_t, std::size_t>, bool> associations;
    for (const auto& ring : input.rings)
        result.repeated_ring_owners +=
            !associations.emplace(std::tuple{ring.layer, ring.ring, ring.hole}, true).second;
    auto mapping =
        build(stack, poly, columns, conductivity, grid, kind, raw_layout, nullptr, &input, &result);
    if (!mapping)
        return mapping.error();
    if (!input.sources.empty()) {
        // Observer rings split sweep intervals, so the observation pass is not the formal
        // product. Keep the plain pass as formal and prove the observed copper agrees
        // with it under the mapping gate (acceptance.md:118) before using ownership.
        auto formal = map_traces(stack, poly, columns, conductivity, grid, kind, raw_layout);
        if (!formal)
            return formal.error();
        const auto& seen = mapping.value();
        const auto& kept = formal.value();
        if (seen.projection.fraction.size() != kept.projection.fraction.size() ||
            seen.layer_volume.size() != kept.layer_volume.size())
            return Error{"trace_mapping", "observation pass changed mapping cardinality"};
        constexpr Real gate = 1e-12;
        const auto relative = [](Real a, Real b) -> Real {
            if (!std::isfinite(a) || !std::isfinite(b))
                return std::numeric_limits<Real>::infinity();
            if (a == b)
                return 0;
            if (a == 0 || b == 0)
                return std::numeric_limits<Real>::infinity(); // zero copper must stay zero
            return std::abs(a - b) / std::max(std::abs(a), std::abs(b));
        };
        Real worst = 0;
        for (std::size_t c = 0; c < kept.projection.fraction.size(); ++c)
            worst =
                std::max(worst, relative(seen.projection.fraction[c], kept.projection.fraction[c]));
        for (std::size_t l = 0; l < kept.layer_volume.size(); ++l)
            worst = std::max(worst, relative(seen.layer_volume[l], kept.layer_volume[l]));
        if (!(worst <= gate))
            return Error{"trace_mapping",
                         "observation pass copper differs from formal mapping beyond 1e-12"};
        result.observer_cells_checked = kept.projection.fraction.size();
        result.observer_layers_checked = kept.layer_volume.size();
        result.observer_max_relative = worst;
        mapping = std::move(formal);
    }
    result.mapping = std::move(mapping.value());
    for (const auto& hole : result.holes) {
        result.one_to_many += hole.cells_m3.size() > 1;
        result.duplicated_holes += hole.shared_m3 > 0;
        result.unassigned_holes += hole.cells_m3.empty();
    }
    return result;
}
Expected<bool> write_attribution_csv(std::ostream& output,
                                     const AttributionInput& input,
                                     const AttributedMapping& result) {
    if (input.holes.size() != result.holes.size())
        return Error{"trace_attribution", "identity/consumption cardinality mismatch"};
    output << "id,net,padstack,first,last,cell_count,cell_indices,consumed_copper_m3,"
              "analytic_union_m3,consumed_minus_union_m3,shared_copper_m3,criterion_status,"
              "unverified_reason\n";
    for (std::size_t i = 0; i < input.holes.size(); ++i) {
        const auto& identity = input.holes[i];
        const auto& hole = result.holes[i];
        std::ostringstream row;
        row << std::setprecision(17);
        const auto quoted = [&](const std::string& value) {
            row << '"';
            for (char c : value) {
                row << c;
                if (c == '"')
                    row << '"';
            }
            row << "\",";
        };
        for (const auto* text :
             {&identity.id, &identity.net, &identity.padstack, &identity.first, &identity.last})
            quoted(*text);
        row << hole.cells_m3.size() << ",\"";
        bool first = true;
        for (const auto& [cell, volume] : hole.cells_m3) {
            if (!first)
                row << ';';
            first = false;
            row << cell;
        }
        row << "\"," << hole.consumed_m3 << ',';
        if (identity.analytic_union_m3)
            row << *identity.analytic_union_m3 << ','
                << hole.consumed_m3 - *identity.analytic_union_m3;
        else
            row << "UNVERIFIED,UNVERIFIED";
        row << ',' << hole.shared_m3 << ",UNVERIFIED,";
        const std::string reason = identity.analytic_union_m3 ? ""
                                   : identity.unverified_reason.empty()
                                       ? "other"
                                       : identity.unverified_reason;
        // Reasons are diagnostic codes, independent of acceptance tolerance.
        row << reason << '\n';
        output << row.str();
    }
    if (!output)
        return Error{"trace_attribution", "CSV write failed"};
    return true;
}
Expected<Analysis> analyze_traces(const StackModel& stack,
                                  const Polyset& poly,
                                  const std::vector<Column>& columns,
                                  const std::map<std::string, Real>& conductivity,
                                  const Grid& grid,
                                  Kind kind,
                                  std::string_view raw_layout,
                                  bool strip_correction) {
    Analysis result{};
    result.strip_correction = strip_correction;
    auto m = build(stack, poly, columns, conductivity, grid, kind, raw_layout, &result);
    if (!m)
        return m.error();
    result.mapping = std::move(m.value());
    return result;
}
} // namespace chipcae::mesh::trace
