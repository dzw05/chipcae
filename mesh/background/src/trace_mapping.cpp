#include "chipcae/mesh/background/trace_mapping.hpp"

#include "chipcae/io/file_sha256.hpp"
#include "chipcae/material/copper_laminate.hpp"
#include "copper_clip.hpp"

#include <algorithm>
#include <bit>
#include <limits>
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
};
struct LayerData {
    double bottom, top, base, metal;
    std::string metal_id;
    std::vector<Ring> rings;
    std::size_t groups = 0;
    bool opening = false;
    void add(const PolysetLayer& shape, double dbu, bool planar) {
        if (shape.coordinates.empty() && shape.ring_offsets == std::vector<std::int64_t>{0})
            return;
        auto paths = copper_detail::native_copper_paths(shape, dbu);
        require(paths.size() + 1 == shape.ring_offsets.size(), "degenerate ring");
        for (auto& path : paths) {
            Ring r{std::move(path), groups, false, {}, {}};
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

std::vector<LayerData> prepare(const StackModel& stack,
                               const Polyset& poly,
                               const std::vector<Column>& columns,
                               const std::map<std::string, Real>& conductivity,
                               Digest& layout,
                               Digest& phases) {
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
        data.add(*found->second, poly.dbu_m, !data.opening && c.orientation == "planar");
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
};
struct Segment {
    Point a, b;
    size_t slice, group;
    Wide at(size_t axis, Wide u) const {
        auto t = (u - a[axis]) / (b[axis] - a[axis]);
        return a[1 - axis] + t * (b[1 - axis] - a[1 - axis]);
    }
};
struct Crossing {
    Wide height;
    const Segment* edge;
};
struct State {
    int active = 0;
    Wide length = 0;
    bool gap = false;
};

// Between consecutive projected vertices and edge crossings, the order of
// all boundaries is fixed. Each occupied interval has affine height, hence
// its exact integral is width * (height_left + height_right) / 2.
// A straight channel must have no positive-length gap along the entire line.
Wide sweep(const std::vector<Segment>& edges,
           std::vector<Slice>& slices,
           size_t groups,
           size_t axis) {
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
    std::vector<Crossing> events;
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
                    state.length += height - previous;
                else {
                    state.gap = true;
                    full = false;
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
            active -= count != 0;
            count += edge->a[axis] < edge->b[axis] ? 1 : -1;
            active += count != 0;
        }
        advance(1);
        for (size_t j = 0; j < slices.size(); ++j) {
            if (!states[j].gap)
                slices[j].straight[1 - axis] += width;
            if (axis == 0)
                slices[j].fraction += width * states[j].length;
        }
    }
    return common;
}

struct Coverage {
    bool direction = false;
    Wide vertical = 0;
};
struct Candidate {
    const Ring* ring;
    size_t slice;
};
Coverage
clip(Point low, Point high, const std::vector<Candidate>& candidates, std::vector<Slice>& slices) {
    std::vector<Segment> edges;
    std::map<std::pair<size_t, size_t>, size_t> groups;
    Coverage result;
    for (auto [ring, j] : candidates) {
        if (ring->high[0] <= low[0] || ring->low[0] >= high[0])
            continue;
        auto path = copper_detail::clip_ring(ring->path, low, high);
        if (path.size() < 3)
            continue;
        for (auto& p : path)
            for (size_t d = 0; d < 2; ++d)
                p[d] = std::clamp(p[d] / (high[d] - low[d]), 0.L, 1.L);
        auto group = groups.emplace(std::pair{j, ring->group}, groups.size()).first->second;
        auto prev = path.back();
        Wide twice = 0;
        for (auto p : path) {
            edges.push_back({prev, p, j, group});
            twice += prev[0] * p[1] - prev[1] * p[0];
            prev = p;
        }
        result.direction |= ring->oblique && std::abs(twice) > 0;
    }
    if (edges.empty())
        return result;
    result.vertical = sweep(edges, slices, groups.size(), 0);
    sweep(edges, slices, groups.size(), 1);
    return result;
}

// Put certified straight paths in parallel with the series mixture of the
// remaining phases. In z the common column itself has series resistance
// through the different metal layers. No overlap means no parallel term.
struct Equivalent {
    std::array<double, 3> k{};
    double fraction = 0;
    std::uint8_t through = 0;
    bool unconfirmed = false;
};
Equivalent mix(const std::vector<Slice>& slices, Wide common, Kind kind) {
    Equivalent out;
    Wide upper = 0, resistance = 0, metal_r = 0, phi = 0;
    Point planar{};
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
        common = std::min(common, f);
        for (size_t d = 0; d < 2; ++d) {
            const Wide channel = std::min(f, s.straight[d]), rest = 1 - channel;
            const Wide series = (1 - f) / l.base + (f - channel) / l.metal;
            planar[d] += s.weight * (channel * l.metal + (rest > 0 ? rest * rest / series : 0));
            if (!l.opening && channel > 0)
                out.through |= 1 << d;
        }
        if (!l.opening && f > std::max(s.straight[0], s.straight[1]) + 1e-15L)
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
    return out;
}

void project(const std::vector<LayerData>& layers, Real dbu, Mapping& out, Digest& projection) {
    auto& p = out.projection;
    const auto& [xs, ys, zs] = p.grid;
    size_t count = 1;
    for (const auto* axis : {&xs, &ys, &zs}) {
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
    require(zs.front() >= 0 && zs.back() <= layers.back().top, "z outside stack");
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
        for (size_t y = 1; y < ys.size(); ++y) {
            Wide bottom = Wide(ys[y - 1]) / dbu, top = Wide(ys[y]) / dbu;
            std::vector<Candidate> row;
            for (size_t i = 0; i < active.size(); ++i)
                for (const auto& ring : active[i].data->rings)
                    if (ring.high[1] > bottom && ring.low[1] < top)
                        row.push_back({&ring, i});
            auto slices = active;
            for (size_t x = 1; x < xs.size(); ++x) {
                slices = active;
                auto coverage =
                    clip({Wide(xs[x - 1]) / dbu, bottom}, {Wide(xs[x]) / dbu, top}, row, slices);
                const Wide volume = (Wide(xs[x]) - xs[x - 1]) * (Wide(ys[y]) - ys[y - 1]) * dz;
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
                const auto cell = mix(slices, coverage.vertical, out.kind);
                auto [it, inserted] = ids.emplace(cell.k, static_cast<std::uint32_t>(ids.size()));
                if (inserted)
                    out.materials.push_back(cell.k);
                const size_t id = ((x - 1) * (ys.size() - 1) + (y - 1)) * (zs.size() - 1) + z - 1;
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
} // namespace
Expected<Mapping> map_traces(const StackModel& stack,
                             const Polyset& poly,
                             const std::vector<Column>& columns,
                             const std::map<std::string, Real>& conductivity,
                             const Grid& grid,
                             Kind kind,
                             std::string_view raw_layout) try {
    require(kind == Kind::scalar || kind == Kind::diag3, "UNSUPPORTED tensor kind");
    require(!raw_layout.empty(), "missing original layout");
    Mapping out{};
    out.kind = kind;
    out.projection.grid = grid;
    out.raw_sha256 = hash_bytes(raw_layout);
    Digest layout("trace-layout/1"), phases("trace-material/1"), projection("cc_struct_tpfa/1");
    layout.add(out.raw_sha256);
    auto layers = prepare(stack, poly, columns, conductivity, layout, phases);
    out.layout_signature = layout.finish();
    phases.add(out.layout_signature);
    phases.word(static_cast<unsigned>(kind));
    project(layers, poly.dbu_m, out, projection);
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
} // namespace chipcae::mesh::trace
