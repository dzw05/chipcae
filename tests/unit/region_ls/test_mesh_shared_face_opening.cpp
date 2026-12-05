#include "chipcae/mesh/cut/detail/outline_nonconvex.hpp"
#include "chipcae/mesh/cut/region_cut.hpp"
#include "support.hpp"

#ifdef CHIPCAE_ENABLE_MFEM
#include "chipcae/mesh/background/mfem_adapter.hpp"
#endif
#ifdef CHIPCAE_ENABLE_MPI
#include <mpi.h>
#endif

#include <bit>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <tuple>
#include <utility>

namespace {
using chipcae::Index;
using chipcae::Real;
using namespace chipcae::mesh;
using namespace chipcae::mesh::cut;
using Point = std::array<long double, 2>;
using Ring = std::vector<Point>;
using Triangle = std::array<Point, 3>;
using Triple = std::tuple<Index, Index, Local>;
using Ijk = std::array<std::size_t, 3>;
using Vector = std::array<Real, 3>;

void check(bool ok, const std::string& message) {
    sp5::require(ok, message.c_str());
}
template <class T>
T value(Expected<T> result) {
    if (!result)
        check(false, result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}

// Minimal fixture reader copied from test_region_cut_unions.cpp::fixture_field /
// fixture_ring. Read input coordinates as long double, never expected.json.
struct FixtureArray {
    std::vector<FixtureArray> items;
    std::string atom;
};
FixtureArray fixture_array(std::istream& in) {
    in >> std::ws;
    FixtureArray result;
    if (in.peek() == '[') {
        in.get();
        in >> std::ws;
        while (in.peek() != ']') {
            result.items.push_back(fixture_array(in));
            in >> std::ws;
            if (in.peek() == ',') {
                in.get();
                in >> std::ws;
            } else
                check(in.peek() == ']', "fixture array separator");
        }
        in.get();
    } else if (in.peek() == '"') {
        in.get();
        std::getline(in, result.atom, '"');
    } else {
        while (in && in.peek() != ',' && in.peek() != ']' && !std::isspace(in.peek()))
            result.atom += static_cast<char>(in.get());
        check(!result.atom.empty(), "fixture scalar");
    }
    check(bool(in), "complete fixture array");
    return result;
}
FixtureArray fixture_field(const std::string& text, const std::string& name) {
    const auto key = text.find('"' + name + '"');
    check(key != std::string::npos, "fixture field exists");
    const auto colon = text.find(':', key);
    check(colon != std::string::npos, "fixture field colon");
    std::istringstream in(text.substr(colon + 1));
    return fixture_array(in);
}
struct Fixture {
    Ring ring;
    long double thickness{};
};
Fixture fixture(const std::string& name) {
    std::ifstream in(std::filesystem::path(CHIPCAE_SOURCE_DIR) /
                     "tests/contract/fixtures/cutgeom-nc-1.0" / name / "input.json");
    check(bool(in), "open fixture " + name);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    Fixture f;
    for (const auto& p : fixture_field(text, "outline").items) {
        check(p.items.size() == 2, "fixture xy dimension");
        f.ring.push_back({std::stold(p.items[0].atom), std::stold(p.items[1].atom)});
    }
    const auto box = fixture_field(text, "mesh_box");
    check(box.items.size() == 2 && box.items[0].items.size() == 3 && box.items[1].items.size() == 3,
          "fixture mesh_box dimension");
    f.thickness = std::stold(box.items[1].items[2].atom) - std::stold(box.items[0].items[2].atom);
    check(f.thickness > 0, "fixture thickness positive");
    return f;
}
long double cross(Point a, Point b, Point c) {
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}
struct Moments {
    long double area{};
    Point first{};
};
Moments moments(const Ring& ring) {
    Moments out;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const auto a = ring[i], b = ring[(i + 1) % ring.size()];
        const auto c = a[0] * b[1] - b[0] * a[1];
        out.area += c / 2;
        for (int d = 0; d < 2; ++d)
            out.first[d] += c * (a[d] + b[d]) / 6;
    }
    return out;
}
// Independent ear clipping: convex ears with no other vertex in their closed
// triangle. The area check catches overlaps, omissions, and orientation errors.
std::vector<Triangle> triangulate(Ring ring) {
    if (moments(ring).area < 0)
        std::reverse(ring.begin(), ring.end());
    const auto full = moments(ring).area;
    check(full > 0, "oracle ring area positive");
    std::vector<Triangle> triangles;
    while (ring.size() > 3) {
        bool found = false;
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const auto prev = (i + ring.size() - 1) % ring.size(), next = (i + 1) % ring.size();
            const Triangle t{ring[prev], ring[i], ring[next]};
            if (cross(t[0], t[1], t[2]) <= 0)
                continue;
            bool occupied = false;
            for (std::size_t j = 0; j < ring.size(); ++j)
                if (j != prev && j != i && j != next && cross(t[0], t[1], ring[j]) >= 0 &&
                    cross(t[1], t[2], ring[j]) >= 0 && cross(t[2], t[0], ring[j]) >= 0)
                    occupied = true;
            if (occupied)
                continue;
            triangles.push_back(t);
            ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(i));
            found = true;
            break;
        }
        check(found, "oracle ear clipping makes progress");
    }
    check(ring.size() == 3, "oracle final triangle");
    triangles.push_back({ring[0], ring[1], ring[2]});
    long double sum = 0;
    for (const auto& t : triangles)
        sum += cross(t[0], t[1], t[2]) / 2;
    check(std::abs(sum - full) <= 1e-15L * full, "oracle triangles conserve ring area (1e-15)");
    return triangles;
}
Ring clip_halfplane(const Ring& ring, int axis, long double line, bool greater) {
    Ring out;
    auto inside = [&](Point p) { return greater ? p[axis] >= line : p[axis] <= line; };
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const auto a = ring[i], b = ring[(i + 1) % ring.size()];
        const auto ia = inside(a), ib = inside(b);
        if (ia)
            out.push_back(a);
        if (ia != ib) {
            const auto t = (line - a[axis]) / (b[axis] - a[axis]);
            Point p{a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1])};
            p[axis] = line;
            out.push_back(p);
        }
    }
    return out;
}
struct Box {
    Vector lo{}, hi{}, h{};
    Ijk ijk{};
};
Moments intersection(const std::vector<Triangle>& triangles, const Box& b) {
    Moments sum;
    for (const auto& t : triangles) {
        Ring p(t.begin(), t.end());
        for (int d = 0; d < 2; ++d) {
            p = clip_halfplane(p, d, b.lo[d], true);
            p = clip_halfplane(p, d, b.hi[d], false);
        }
        const auto m = moments(p);
        sum.area += m.area;
        for (int d = 0; d < 2; ++d)
            sum.first[d] += m.first[d];
    }
    return sum;
}
std::vector<Box> boxes(const HexMeshArrays& m) {
    std::vector<Box> out(m.elem_gid.size());
    for (std::size_t e = 0; e < out.size(); ++e) {
        auto& b = out[e];
        b.lo.fill(std::numeric_limits<Real>::infinity());
        b.hi.fill(-std::numeric_limits<Real>::infinity());
        for (int v = 0; v < 8; ++v)
            for (int d = 0; d < 3; ++d) {
                const auto x = m.vertices.at(3 * m.hex.at(8 * e + v) + d);
                b.lo[d] = std::min(b.lo[d], x);
                b.hi[d] = std::max(b.hi[d], x);
            }
        for (int d = 0; d < 3; ++d) {
            const auto it = std::lower_bound(m.axes[d].begin(), m.axes[d].end(), b.lo[d]);
            check(it != m.axes[d].end() && *it == b.lo[d] && it + 1 != m.axes[d].end() &&
                      *(it + 1) == b.hi[d],
                  "parent spans one Cartesian interval");
            b.ijk[d] = static_cast<std::size_t>(it - m.axes[d].begin());
            b.h[d] = b.hi[d] - b.lo[d];
        }
    }
    return out;
}
Footprint footprint(const Ring& ring) {
    Footprint f;
    f.box = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    for (const auto& p : ring) {
        f.polygon.push_back({static_cast<Real>(p[0]), static_cast<Real>(p[1])});
        for (int d = 0; d < 2; ++d) {
            f.box[d] = std::min(f.box[d], static_cast<Real>(p[d]));
            f.box[d + 2] = std::max(f.box[d + 2], static_cast<Real>(p[d]));
        }
    }
    return f;
}
Layer solid_layer(const std::string& name, Real thickness, Local n) {
    Layer l;
    l.name = name;
    l.kind = "Explicit";
    l.material = "solid";
    l.body = name;
    l.thickness = thickness;
    l.n_elem_min = n;
    return l;
}
Layer region_layer(const std::string& name, const Fixture& f) {
    auto l = solid_layer(name, static_cast<Real>(f.thickness), 1);
    l.material.clear();
    l.body.clear();
    l.regions = {{name + "_region", "solid", name, footprint(f.ring)}};
    return l;
}
StackModel stack(const Fixture& f, bool sandwich = false) {
    StackModel s;
    s.id = "shared_face_acceptance";
    s.unit = "m";
    s.outline.box = {0, 0, .02, .02};
    s.layers = {solid_layer("base", .001, 2), region_layer("lid", f)};
    if (sandwich)
        s.layers.push_back(solid_layer("cover", .001, 1));
    return s;
}
struct Sample {
    StackModel stack;
    HexMeshArrays original, mesh;
    CutLayerArrays cut;
};
Sample build(StackModel s) {
    for (auto& l : s.layers)
        l.n_elem_min = std::max(l.n_elem_min, Local{1});
    auto background = s;
    background.outline.polygon.clear();
    GridOptions o;
    o.nx = o.ny = 8;
    o.levels = 1;
    o.max_ratio = 10;
    o.ranks = 1;
    auto mesh = value(build_tensor_grid(background, o));
    const auto original = mesh;
    const auto geometry = value(region_cut_planes(s, mesh));
    auto result = value(chipcae::mesh::cut::detail::apply_outline_cut_general(
        mesh, s.outline, CutOptions{}, geometry));
    return {
        std::move(s), original, std::move(mesh), result ? std::move(*result) : CutLayerArrays{}};
}

struct Records {
    std::array<std::vector<Index>, 2> gid;
    std::vector<Local> side;
    std::vector<Real> area;
    std::vector<Vector> centroid;
};
Records records(const CutLayerArrays& c) {
    return {c.psf_elem_gid, c.psf_side, c.psf_area, c.psf_centroid};
}
struct State {
    std::vector<Box> box;
    std::map<Index, std::size_t> elem;
    std::map<Ijk, std::size_t> cartesian;
    std::map<std::size_t, std::size_t> row;
    std::set<std::size_t> voids;
};
State state(const Sample& s) {
    State t;
    t.box = boxes(s.mesh);
    for (std::size_t e = 0; e < t.box.size(); ++e) {
        check(t.elem.emplace(s.mesh.elem_gid[e], e).second, "retained GIDs unique");
        check(t.cartesian.emplace(t.box[e].ijk, e).second, "retained cell intervals unique");
    }
    for (std::size_t r = 0; r < s.cut.cut_elem.size(); ++r) {
        const auto e = static_cast<std::size_t>(s.cut.cut_elem.at(r));
        check(s.mesh.elem_gid.at(e) == s.cut.cut_elem_gid.at(r), "finalized cut GID maps to cell");
        check(t.row.emplace(e, r).second, "cut cell unique");
    }
    for (auto e : s.cut.void_elem)
        t.voids.insert(static_cast<std::size_t>(e));
    return t;
}
struct Opening {
    Real area{};
    Vector centroid{};
};
std::array<Opening, 6> openings(const Sample& s, const State& t, std::size_t e) {
    const auto& b = t.box.at(e);
    std::array<Opening, 6> out{};
    const auto row = t.row.find(e);
    if (row == t.row.end()) {
        for (int side = 0; side < 6; ++side) {
            const int d = side / 2;
            auto& f = out[side];
            f.area = b.h[(d + 1) % 3] * b.h[(d + 2) % 3];
            for (int a = 0; a < 3; ++a)
                f.centroid[a] = b.lo[a] + b.h[a] / 2;
            f.centroid[d] = s.mesh.axes[d].at(b.ijk[d] + side % 2);
        }
    } else {
        std::array<long double, 6> sum{};
        std::array<std::array<long double, 3>, 6> moment{};
        const auto r = row->second;
        for (auto q = s.cut.sq_off.at(r); q < s.cut.sq_off.at(r + 1); ++q) {
            const auto side = s.cut.sq_side.at(q);
            const auto w = s.cut.sq_w.at(q);
            check(side >= -1 && side <= 5 && std::isfinite(w), "valid surface quadrature");
            if (side < 0 || w == 0)
                continue;
            sum[side] += w;
            for (int d = 0; d < 3; ++d) {
                const Real offset = b.h[d] * s.cut.sq_xi[d].at(q);
                moment[side][d] += static_cast<long double>(w) * offset;
            }
        }
        for (int side = 0; side < 6; ++side)
            if (sum[side] > 0) {
                out[side].area = static_cast<Real>(sum[side]);
                for (int d = 0; d < 3; ++d)
                    out[side].centroid[d] =
                        b.lo[d] + static_cast<Real>(moment[side][d] / sum[side]);
            }
    }
    return out;
}
using ExpectedFaces = std::map<Triple, Moments>;
// Derive expected triples from INPUT layer adjacency and the uncut background
// lattice, without consulting cut membership, sq arrays, or exported records.
// This polygon oracle covers z faces; multi_interval_faces checks all six sides
// against analytic plane intersections, including x/y partial openings.
ExpectedFaces expected_faces(const Sample& s, const std::vector<Triangle>& triangles) {
    const auto bs = boxes(s.original);
    std::map<Ijk, std::size_t> lattice;
    for (std::size_t e = 0; e < bs.size(); ++e)
        lattice.emplace(bs[e].ijk, e);
    std::map<std::string, std::size_t> layers;
    for (std::size_t l = 0; l < s.stack.layers.size(); ++l)
        layers.emplace(s.stack.layers[l].name, l);
    auto layer_of = [&](std::size_t e) {
        return layers.at(s.original.attr_table.entries.at(s.original.attribute.at(e) - 1).layer);
    };
    ExpectedFaces out;
    for (std::size_t e = 0; e < bs.size(); ++e) {
        const auto layer = layer_of(e);
        if (s.stack.layers[layer].regions.empty())
            continue;
        const auto m = intersection(triangles, bs[e]);
        const auto full = static_cast<long double>(bs[e].h[0]) * bs[e].h[1];
        if (!(m.area > 0) || std::abs(full - m.area) <= 1e-12L * full)
            continue;
        for (Local side : {4, 5}) {
            auto ijk = bs[e].ijk;
            if (side == 4 && ijk[2] == 0)
                continue;
            if (side == 4)
                --ijk[2];
            else
                ++ijk[2];
            const auto n = lattice.find(ijk);
            if (n == lattice.end())
                continue;
            const auto neighbor_layer = layer_of(n->second);
            if (neighbor_layer == layer || !s.stack.layers[neighbor_layer].regions.empty() ||
                s.stack.layers[neighbor_layer].material.empty())
                continue;
            out.emplace(Triple{s.original.elem_gid[e], s.original.elem_gid[n->second], side}, m);
        }
    }
    return out;
}
void record_shape(const Records& r) {
    const auto n = r.area.size();
    check(r.gid[0].size() == n && r.gid[1].size() == n && r.side.size() == n &&
              r.centroid.size() == n,
          "all psf vectors have equal record counts");
    for (std::size_t i = 0; i < n; ++i) {
        check(r.side[i] >= 0 && r.side[i] <= 5, "psf side in [0,5]");
        check(std::isfinite(r.area[i]) && r.area[i] > 0, "psf area finite and positive");
        for (auto x : r.centroid[i])
            check(std::isfinite(x), "psf centroid finite");
        if (i)
            check(std::pair{r.gid[0][i - 1], r.side[i - 1]} < std::pair{r.gid[0][i], r.side[i]},
                  "psf records strictly ordered by (cut_gid,side)");
    }
}
void record_values(const Sample& s, const State& t, const Records& r) {
    record_shape(r);
    for (std::size_t i = 0; i < r.area.size(); ++i) {
        check(t.elem.contains(r.gid[0][i]) && t.elem.contains(r.gid[1][i]), "psf GIDs retained");
        const auto e = t.elem.at(r.gid[0][i]), n = t.elem.at(r.gid[1][i]);
        check(t.row.contains(e) && !t.row.contains(n) && !t.voids.contains(e) &&
                  !t.voids.contains(n),
              "psf connects cut cell to nonvoid uncut neighbor");
        auto adjacent = t.box[e].ijk;
        const auto side = r.side[i], axis = side / 2;
        check(side % 2 || adjacent[axis] > 0, "psf minus neighbor exists");
        if (side % 2)
            ++adjacent[axis];
        else
            --adjacent[axis];
        check(adjacent == t.box[n].ijk, "psf GIDs adjacent across specified side");
        const auto f = openings(s, t, e)[side];
        check(f.area > 0 && std::abs(f.area - r.area[i]) <= 1e-12 * std::max(f.area, r.area[i]),
              "cut-side area equals psf_area (1e-12 relative)");
        const auto full = t.box[n].h[(axis + 1) % 3] * t.box[n].h[(axis + 2) % 3];
        check(std::abs(full - f.area) > 1e-12 * std::max(full, f.area),
              "psf registration requires significant full-face difference");
        for (int d = 0; d < 3; ++d)
            check(std::abs(f.centroid[d] - r.centroid[i][d]) <=
                      1e-12 * std::min(t.box[e].h[d], t.box[n].h[d]),
                  "cut-side centroid equals psf_centroid (1e-12 min h)");
    }
}
void oracle_opening(
    const Sample& s, const State& t, const Triple& key, const Moments& exact, const Opening& f) {
    const auto [gid, neighbor, side] = key;
    check(t.elem.contains(gid) && t.elem.contains(neighbor), "oracle pair survives finalization");
    const auto e = t.elem.at(gid), n = t.elem.at(neighbor);
    const auto& b = t.box[e];
    const long double full = static_cast<long double>(b.h[0]) * b.h[1];
    check(std::abs(f.area - exact.area) <= 1e-12L * full,
          "opening area agrees with independent triangle/rectangle oracle");
    for (int d = 0; d < 2; ++d)
        check(std::abs(static_cast<long double>(f.area) * f.centroid[d] - exact.first[d]) <=
                  1e-12L * full * std::max(b.h[0], b.h[1]),
              "opening first moment agrees with independent oracle");
    const auto z = s.mesh.axes[2].at(b.ijk[2] + side % 2);
    check(std::abs(f.centroid[2] - z) <= 1e-12 * std::min(b.h[2], t.box[n].h[2]),
          "opening centroid lies on interface z");
}
void oracle_values(const Sample& s,
                   const State& t,
                   const ExpectedFaces& expected,
                   const Records& r) {
    record_values(s, t, r);
    std::set<Triple> actual;
    for (std::size_t i = 0; i < r.area.size(); ++i)
        actual.emplace(r.gid[0][i], r.gid[1][i], r.side[i]);
    std::set<Triple> wanted;
    for (const auto& [key, m] : expected) {
        (void)m;
        wanted.insert(key);
    }
    check(actual == wanted,
          "psf triples equal independent geometry/layer oracle: actual=" +
              std::to_string(actual.size()) + " expected=" + std::to_string(wanted.size()));
    for (std::size_t i = 0; i < r.area.size(); ++i) {
        const Triple key{r.gid[0][i], r.gid[1][i], r.side[i]};
        oracle_opening(s, t, key, expected.at(key), {r.area[i], r.centroid[i]});
    }
}
// Reproduce grid.cpp's all-axis face keys and unchanged area/centroid gates.
// Only the uncut opening in a registered pair is replaced by shared values.
void pairing(const Sample& s, const State& t, const Records& r) {
    record_values(s, t, r);
    std::map<Triple, std::size_t> registered;
    for (std::size_t i = 0; i < r.area.size(); ++i)
        registered.emplace(Triple{r.gid[0][i], r.gid[1][i], r.side[i]}, i);
    struct Face {
        std::size_t elem;
        Local side;
        Opening opening;
    };
    std::map<std::array<std::size_t, 4>, Face> pending;
    std::set<std::size_t> resolved;
    for (const auto& [gid, e] : t.elem) {
        if (t.voids.contains(e))
            continue;
        const auto fs = openings(s, t, e);
        const auto& b = t.box[e];
        for (Local side = 0; side < 6; ++side) {
            auto f = fs[side];
            if (!(f.area > 0))
                continue;
            const int d = side / 2;
            const std::array<std::size_t, 4> key{static_cast<std::size_t>(d),
                                                 b.ijk[d] + side % 2,
                                                 b.ijk[(d + 1) % 3],
                                                 b.ijk[(d + 2) % 3]};
            const auto it = pending.find(key);
            if (it == pending.end()) {
                pending.emplace(key, Face{e, side, f});
                continue;
            }
            const auto old = it->second;
            auto a = old.opening;
            const auto old_gid = s.mesh.elem_gid[old.elem];
            const auto first = registered.find({old_gid, gid, old.side});
            const auto second = registered.find({gid, old_gid, side});
            check(first == registered.end() || second == registered.end(), "one record per pair");
            const auto rec = first != registered.end() ? first : second;
            if (rec != registered.end()) {
                const auto i = rec->second;
                auto& uncut = first != registered.end() ? f : a;
                check(uncut.area - r.area[i] >= 0, "uncut remainder full_area - psf_area >= 0");
                uncut = {r.area[i], r.centroid[i]};
                check(resolved.insert(i).second, "psf record resolves once");
            }
            std::ostringstream context;
            context << std::setprecision(17) << "opening mismatch gids=" << old_gid << ',' << gid
                    << " area first=" << a.area << " second=" << f.area << " axis=" << d
                    << " (missing shared-face record or inconsistent opening)";
            check(std::abs(a.area - f.area) <= 1e-12 * std::max(a.area, f.area), context.str());
            for (int axis = 0; axis < 3; ++axis)
                check(std::abs(a.centroid[axis] - f.centroid[axis]) <=
                          1e-12 * std::min(b.h[axis], t.box[old.elem].h[axis]),
                      "paired centroid mismatch at unchanged 1e-12 min h gate");
            pending.erase(it);
        }
    }
    check(resolved.size() == r.area.size(), "every psf record resolves to a face pair");
}
struct Runner {
    int failures = 0;
    template <class F>
    void test(const std::string& name, F f) {
        try {
            f();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    }
};
void positive(Runner& runner, const std::string& name, const Fixture& f, bool sandwich = false) {
    runner.test(name + "/setup", [&] {
        const auto s = build(stack(f, sandwich));
        const auto t = state(s);
        const auto triangles = triangulate(f.ring);
        const auto expected = expected_faces(s, triangles);
        const auto r = records(s.cut);
        check(!expected.empty(), "positive fixture has partial openings from independent oracle");
        if (sandwich) {
            std::set<Local> sides;
            for (const auto& [key, m] : expected) {
                (void)m;
                sides.insert(std::get<2>(key));
            }
            check(sides.contains(4) && sides.contains(5), "sandwich expects both zmin and zmax");
        }
        std::cout << name << " measured psf_records=" << r.area.size()
                  << " oracle_expected=" << expected.size() << '\n';
        runner.test(name + "/cut_quadrature_oracle", [&] {
            for (const auto& [key, m] : expected) {
                const auto [gid, neighbor, side] = key;
                check(t.elem.contains(gid) && t.elem.contains(neighbor), "oracle GIDs retained");
                const auto e = t.elem.at(gid);
                check(t.row.contains(e) && !t.row.contains(t.elem.at(neighbor)),
                      "oracle pair is cut/uncut");
                oracle_opening(s, t, key, m, openings(s, t, e)[side]);
            }
        });
        runner.test(name + "/pairing", [&] { pairing(s, t, r); });
        runner.test(name + "/records_oracle", [&] {
            oracle_values(s, t, expected, r);
            check(!r.area.empty(), "positive exported record set nonempty");
            if (sandwich)
                check(std::find(r.side.begin(), r.side.end(), 4) != r.side.end() &&
                          std::find(r.side.begin(), r.side.end(), 5) != r.side.end(),
                      "sandwich exports both zmin and zmax");
        });
    });
}
void empty_control(const Sample& s) {
    const auto r = records(s.cut);
    record_shape(r);
    check(r.area.empty(), "negative control exports no psf records");
    pairing(s, state(s), r);
}
void multi_interval_faces(bool coarse_axes) {
    HexMeshArrays mesh;
    mesh.attr_table.entries = {{"center", "", 1, 1}, {"neighbors", "", 1, 2}};
    mesh.attr_table.bodies = {{"center", 1}, {"neighbors", 2}};
    std::map<Vector, Local> vertices;
    const auto add_cell = [&](Vector lo, Vector hi, Local attribute, Index gid) {
        constexpr int corner[8][3] = {
            {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
        for (const auto& c : corner) {
            Vector p{};
            for (int d = 0; d < 3; ++d)
                p[d] = c[d] ? hi[d] : lo[d];
            const auto [it, inserted] = vertices.emplace(p, static_cast<Local>(vertices.size()));
            if (inserted) {
                mesh.vertices.insert(mesh.vertices.end(), p.begin(), p.end());
                mesh.node_gid.push_back(it->second);
                mesh.node_layer.push_back(0);
                mesh.node_column.push_back(0);
            }
            mesh.hex.push_back(it->second);
        }
        mesh.attribute.push_back(attribute);
        mesh.elem_gid.push_back(gid);
        mesh.partitioning.push_back(0);
    };
    add_cell({0, 0, 0}, {2, 2, 2}, 1, 100);
    for (Local side = 0; side < 6; ++side) {
        Vector lo{0, 0, 0}, hi{2, 2, 2};
        const auto axis = side / 2;
        lo[axis] = side % 2 ? 2 : -2;
        hi[axis] = side % 2 ? 4 : 0;
        add_cell(lo, hi, 2, 200 + side);
    }
    // These cells touch only edges/corners, or are separated by a gap.
    add_cell({2, 2, 0}, {4, 4, 2}, 2, 300);
    add_cell({2, 2, 2}, {4, 4, 4}, 2, 301);
    add_cell({6, 0, 0}, {8, 2, 2}, 2, 302);
    for (auto& axis : mesh.axes)
        // Coarse metadata makes distinct lower corners collide under lower_bound.
        // Fine metadata splits each real cell into multiple axis intervals.
        axis = coarse_axes ? std::vector<Real>{-2, 4, 8}
                           : std::vector<Real>{-2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8};
    CutGeometry geometry;
    geometry.planes.push_back({1, {1, 1, 1}, 3});
    const auto cut = value(build_cut_layer(mesh, geometry, {}));
    check(cut.cut_elem_gid == std::vector<Index>{100}, "only center is cut");
    const auto r = records(cut);
    record_shape(r);
    check(r.area.size() == 6, "multi-interval center has six partial shared faces");
    for (Local side = 0; side < 6; ++side) {
        check(r.gid[0][side] == 100 && r.gid[1][side] == 200 + side && r.side[side] == side,
              "extent matching selects the opposite full face in every direction");
        // x+y+z <= 3 in [0,2]^3: a minimum face is a square minus a
        // unit right triangle; a maximum face is a unit right triangle.
        const Real area = side % 2 ? .5 : 3.5;
        check(std::abs(r.area[side] - area) <= 1e-12 * area,
              "multi-interval shared area agrees with analytic geometry (1e-12)");
        for (int d = 0; d < 3; ++d) {
            const Real centroid =
                d == side / 2 ? (side % 2 ? 2 : 0) : (side % 2 ? Real(1) / 3 : Real(19) / 21);
            check(std::abs(r.centroid[side][d] - centroid) <= 2e-12,
                  "multi-interval centroid agrees with analytic geometry (1e-12 h)");
        }
    }
}
#ifdef CHIPCAE_ENABLE_MFEM
void local_cut_single_rank() {
    auto s = build(stack(fixture("l_shape")));
    auto adapter = value(MfemAdapter::create(s.mesh, chipcae::Communicator::world()));
    check(chipcae::Communicator::world().size() == 1, "N4 requires single rank");
    ActivationMask active;
    for (std::size_t a = 1; a <= s.mesh.attr_table.entries.size(); ++a)
        if (static_cast<Local>(a) != s.cut.void_attribute)
            active.push_back(static_cast<Local>(a));
    auto cache = value(GhostPenaltyCache::prepare(s.mesh, s.cut, {active}));
    check(value(adapter.backfill_gp(s.cut, cache)), "GP faces backfilled before localization");
    const auto local = value(adapter.local_cut(s.cut));
    const auto a = records(s.cut), b = records(local);
    record_shape(a);
    record_shape(b);
    check(!a.area.empty(), "P1 localization must exercise nonempty shared-face records");
    check(a.gid == b.gid && a.side == b.side, "local_cut preserves global GIDs, sides and order");
    check(a.area.size() == b.area.size(), "local_cut preserves psf record count");
    static_assert(sizeof(Real) == sizeof(std::uint64_t));
    for (std::size_t i = 0; i < a.area.size(); ++i) {
        check(std::bit_cast<std::uint64_t>(a.area[i]) == std::bit_cast<std::uint64_t>(b.area[i]),
              "local_cut copies area bitwise");
        for (int d = 0; d < 3; ++d)
            check(std::bit_cast<std::uint64_t>(a.centroid[i][d]) ==
                      std::bit_cast<std::uint64_t>(b.centroid[i][d]),
                  "local_cut copies centroid bitwise");
    }
}
#endif
} // namespace

int main(int argc, char** argv) {
#ifdef CHIPCAE_ENABLE_MPI
    MPI_Init(&argc, &argv);
    struct MpiGuard {
        ~MpiGuard() { MPI_Finalize(); }
    } mpi_guard;
#else
    (void)argc;
    (void)argv;
#endif
    return sp5::run([] {
        const auto start = std::chrono::steady_clock::now();
        Runner runner;
        runner.test("multi_interval_faces", [] { multi_interval_faces(false); });
        runner.test("colliding_lower_corner_indices", [] { multi_interval_faces(true); });
        for (const auto* name :
             {"l_shape", "v_shape", "r_shape", "l1_corner", "chamfer_lid_octagon"})
            positive(runner, name, fixture(name));
        positive(runner, "sandwich_stack", fixture("l_shape"), true);
        runner.test("aligned_controls/convex_split2",
                    [] { empty_control(build(stack(fixture("convex_split2")))); });
        runner.test("aligned_controls/axis_square", [] {
            const Fixture square{{{.002L, .002L}, {.018L, .002L}, {.018L, .018L}, {.002L, .018L}},
                                 .001L};
            empty_control(build(stack(square)));
        });
        runner.test("outline_only", [] {
            const auto f = fixture("l_shape");
            auto s = stack(f);
            s.outline.polygon = footprint(f.ring).polygon;
            s.layers.back() = solid_layer("lid", static_cast<Real>(f.thickness), 1);
            empty_control(build(std::move(s)));
        });
        runner.test("cut_cut_not_registered", [] {
            auto model = stack(fixture("l_shape"));
            model.layers.front() = region_layer("lower", fixture("l_shape"));
            model.layers.back() = region_layer("upper", fixture("chamfer_lid_octagon"));
            const auto s = build(std::move(model));
            const auto t = state(s);
            check(!t.row.empty(), "N3 exercises cut records");
            // Differing cut-cut openings are intentionally outside the contract.
            record_values(s, t, records(s.cut));
        });
#ifdef CHIPCAE_ENABLE_MFEM
        runner.test("local_cut_single_rank", local_cut_single_rank);
#endif
        const auto seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
        std::cout << "measured runtime_seconds=" << seconds.count() << '\n';
        check(runner.failures == 0,
              "mesh_shared_face_opening: " + std::to_string(runner.failures) +
                  " failing subchecks");
    });
}
