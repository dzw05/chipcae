#include "chipcae/mesh/cut/plane_cut.hpp"
#include "support.hpp"

#include <bit>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <type_traits>

namespace {
using namespace chipcae;
using namespace chipcae::mesh;
using namespace chipcae::mesh::cut;
using Cell = std::array<std::size_t, 3>;
using XY = std::array<std::uint64_t, 2>;
using XYZ = std::array<std::uint64_t, 3>;
constexpr Real h = 1e-4;
constexpr long double hl = 1e-4L;

void check(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
void near(long double actual, long double expected, const std::string& context) {
    std::ostringstream out;
    out << std::setprecision(21) << context << ": actual=" << actual << " expected=" << expected;
    check(std::isfinite(actual) && std::abs(actual - expected) <= 1e-12L * std::abs(expected),
          out.str());
}
std::uint64_t bits(Real v) {
    // Geometry comparisons normalize signed zero; determinism comparisons below do not.
    return std::bit_cast<std::uint64_t>(v == 0 ? Real(0) : v);
}
std::array<Real, 3> point(const std::vector<Real>& xyz, std::size_t id) {
    return {xyz.at(3 * id), xyz.at(3 * id + 1), xyz.at(3 * id + 2)};
}
std::pair<std::array<Real, 3>, std::array<Real, 3>> bounds(const HexMeshArrays& m, std::size_t e) {
    auto lo = point(m.vertices, static_cast<std::size_t>(m.hex.at(8 * e)));
    auto hi = lo;
    for (std::size_t v = 0; v < 8; ++v) {
        const auto p = point(m.vertices, static_cast<std::size_t>(m.hex.at(8 * e + v)));
        for (std::size_t d = 0; d < 3; ++d) {
            lo[d] = std::min(lo[d], p[d]);
            hi[d] = std::max(hi[d], p[d]);
        }
    }
    return {lo, hi};
}
long double box_volume(const HexMeshArrays& m, std::size_t e) {
    const auto [lo, hi] = bounds(m, e);
    long double volume = 1;
    for (std::size_t d = 0; d < 3; ++d)
        volume *= static_cast<long double>(hi[d]) - lo[d];
    check(std::isfinite(volume) && volume > 0, "positive finite retained box volume");
    return volume;
}
std::size_t axis_index(const std::vector<Real>& axis, Real v) {
    const auto it = std::lower_bound(axis.begin(), axis.end(), v);
    check(it != axis.end() && bits(*it) == bits(v), "fixture vertex must lie on an axis");
    return static_cast<std::size_t>(it - axis.begin());
}
struct Fixture {
    HexMeshArrays mesh;
    std::map<Cell, Index> gids;
    BodyId body;
};
Fixture fixture() {
    auto s = sp5::stack();
    s.layers[0].n_elem_min = 3;
    s.layers[0].thickness = 3;
    s.layers[0].regions = {sp5::box("solid", 0, 0, 8, 8)};
    auto m = sp5::grid(s, 8);
    check(m.elem_gid.size() == 192 && m.attr_table.entries.size() == 1,
          "fixture must be 8x8x3 with one material/body");
    const auto original_axes = m.axes;
    m.axes[2] = {0, 5e-5, 1e-4, 1.5e-4};
    for (std::size_t d = 0; d < 2; ++d) {
        check(m.axes[d].size() == 9, "fixture must have nine horizontal gridlines");
        for (std::size_t i = 0; i < 9; ++i)
            m.axes[d][i] = static_cast<Real>(i) * h;
    }
    check(original_axes[2].size() == 4, "fixture must have four z gridlines");
    for (std::size_t v = 0; v < m.node_gid.size(); ++v)
        for (std::size_t d = 0; d < 3; ++d)
            m.vertices[3 * v + d] =
                m.axes[d].at(axis_index(original_axes[d], m.vertices[3 * v + d]));
    Fixture f{std::move(m), {}, 0};
    f.body = f.mesh.attr_table.entries.front().body;
    // Tensor-grid GIDs follow Morton columns, not row-major (i,j,k).
    // Save their geometric identity before mutable finalization removes cells.
    for (std::size_t e = 0; e < f.mesh.elem_gid.size(); ++e) {
        const auto [lo, hi] = bounds(f.mesh, e);
        Cell cell{};
        for (std::size_t d = 0; d < 3; ++d) {
            cell[d] = axis_index(f.mesh.axes[d], lo[d]);
            check(axis_index(f.mesh.axes[d], hi[d]) == cell[d] + 1,
                  "fixture cell must span adjacent gridlines");
        }
        check(f.gids.emplace(cell, f.mesh.elem_gid[e]).second, "unique fixture cell");
    }
    check(f.gids.size() == 192, "all original cell GIDs saved");
    return f;
}
CutGeometry geometry(const Fixture& f, char name) {
    const auto plane = [&](std::array<Real, 3> n, Real d) {
        const Real norm = std::hypot(n[0], n[1], n[2]);
        for (auto& x : n)
            x /= norm;
        return Plane{f.body, n, d / norm};
    };
    switch (name) {
    case 'A':
        return {{plane({1, 1, 0}, 4.1 * h)}};
    case 'B':
        return {{plane({1, 0, 0}, .37 * h), plane({1, .3, 0}, .41 * h)}};
    case 'D':
        return {{plane({1, 0, .2}, 4.5 * h)}};
    case 'F':
        return {{plane({1, 1, 0}, 20 * h)}};
    case 'S':
        return {{plane({1, 1, 0}, 4 * h)}};
    default:
        throw std::runtime_error("unknown fixture geometry");
    }
}
struct Result {
    HexMeshArrays mesh;
    CutLayerArrays cut;
};
Result build(const Fixture& f, const CutGeometry& g, bool export_polyhedra = true) {
    auto m = f.mesh;
    CutOptions options;
    options.export_polyhedra = export_polyhedra;
    auto result = build_cut_layer(m, g, options);
    if (!result)
        throw std::runtime_error("build_cut_layer: " + result.error().path + ": " +
                                 result.error().reason);
    check(result.value().polyhedra.has_value() == export_polyhedra,
          "export option controls polyhedra presence");
    return {std::move(m), std::move(result.value())};
}
std::size_t index(Index id, std::size_t size) {
    check(id >= 0 && static_cast<std::uint64_t>(id) < size, "CSR index in range");
    return static_cast<std::size_t>(id);
}
void offsets(const std::vector<Index>& off, std::size_t size, std::size_t minimum) {
    check(!off.empty() && off.front() == 0 && off.back() >= 0 &&
              static_cast<std::uint64_t>(off.back()) == size,
          "CSR starts at zero and covers its connectivity");
    for (std::size_t i = 1; i < off.size(); ++i)
        check(off[i] >= off[i - 1] && static_cast<std::uint64_t>(off[i] - off[i - 1]) >= minimum,
              "CSR offsets monotone with nondegenerate entries");
}
std::set<std::size_t> vertices(const CutPolyhedra& p, std::size_t poly) {
    std::set<std::size_t> ids;
    for (Index i = p.poly_off.at(poly); i < p.poly_off.at(poly + 1); ++i) {
        const auto face =
            index(p.poly_faces.at(static_cast<std::size_t>(i)), p.face_off.size() - 1);
        for (Index j = p.face_off.at(face); j < p.face_off.at(face + 1); ++j)
            ids.insert(index(p.face_conn.at(static_cast<std::size_t>(j)), p.points.size() / 3));
    }
    return ids;
}
void valid_export(const Result& r) {
    check(r.cut.polyhedra.has_value(), "successful build must provide requested export");
    const auto& p = *r.cut.polyhedra;
    const auto np = p.points.size() / 3;
    const auto nc = p.parent_elem_gid.size();
    check(p.points.size() % 3 == 0 && p.point_xi.size() == p.points.size() &&
              p.point_parent_elem.size() == np,
          "export point arrays have matching lengths");
    check(p.body.size() == nc && p.layer_id.size() == nc && p.material_id.size() == nc &&
              p.cell_kind.size() == nc && p.volume.size() == nc && p.volfrac_ref.size() == nc &&
              p.poly_off.size() == nc + 1,
          "export cell arrays have matching lengths");
    offsets(p.poly_off, p.poly_faces.size(), 4);
    offsets(p.face_off, p.face_conn.size(), 3);
    for (const auto v : p.points)
        check(std::isfinite(v), "finite exported coordinate");
    for (const auto v : p.point_xi)
        check(std::isfinite(v), "finite exported reference coordinate");
    for (const auto id : p.point_parent_elem)
        index(id, r.mesh.elem_gid.size());
    for (const auto id : p.face_conn)
        index(id, np);
    for (const auto id : p.poly_faces)
        index(id, p.face_off.size() - 1);
    for (std::size_t c = 0; c < nc; ++c) {
        check(std::isfinite(p.volume[c]) && p.volume[c] > 0 && std::isfinite(p.volfrac_ref[c]) &&
                  p.volfrac_ref[c] > 0,
              "positive finite exported volume and fraction");
        for (const auto v : vertices(p, c))
            check(r.mesh.elem_gid.at(static_cast<std::size_t>(p.point_parent_elem[v])) ==
                      p.parent_elem_gid[c],
                  "export point parent matches polyhedron parent after finalization");
    }
    check(std::set<Index>(p.parent_elem_gid.begin(), p.parent_elem_gid.end()).size() == nc,
          "unique exported parents");
}
struct Shape {
    std::size_t faces, vertices;
    long double volume;
};
using ExpectedCells = std::map<Cell, Shape>;

// Independent 2D half-plane intersection in long double, in units of h.
// It does not use cut geometry, exported coordinates, or production helpers.
long double isolated_area(std::size_t i, std::size_t j) {
    using P = std::array<long double, 2>;
    const auto x = static_cast<long double>(i), y = static_cast<long double>(j);
    std::vector<P> polygon{{x, y}, {x + 1, y}, {x + 1, y + 1}, {x, y + 1}};
    for (const auto plane :
         {std::array<long double, 3>{1, 0, .37L}, std::array<long double, 3>{1, .3L, .41L}}) {
        std::vector<P> next;
        for (std::size_t e = 0; e < polygon.size(); ++e) {
            const auto a = polygon[e], b = polygon[(e + 1) % polygon.size()];
            const auto pa = plane[0] * a[0] + plane[1] * a[1] - plane[2];
            const auto pb = plane[0] * b[0] + plane[1] * b[1] - plane[2];
            if (pa <= 0)
                next.push_back(a);
            if ((pa < 0 && pb > 0) || (pa > 0 && pb < 0)) {
                const auto t = pa / (pa - pb);
                next.push_back({a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1])});
            }
        }
        polygon = std::move(next);
    }
    long double twice_area = 0;
    for (std::size_t e = 0; e < polygon.size(); ++e) {
        const auto a = polygon[e], b = polygon[(e + 1) % polygon.size()];
        twice_area += a[0] * b[1] - b[0] * a[1];
    }
    return std::abs(twice_area) / 2;
}
ExpectedCells expected_cells(const Fixture& f, char name) {
    ExpectedCells cells;
    for (const auto& [cell, gid] : f.gids) {
        (void)gid;
        const auto [i, j, k] = cell;
        const long double z0 = f.mesh.axes[2][k], z1 = f.mesh.axes[2][k + 1];
        const auto prism = [&](std::size_t nf, std::size_t nv, long double area) {
            cells.emplace(cell, Shape{nf, nv, area * hl * hl * (z1 - z0)});
        };
        if (name == 'A' && (i + j == 3 || i + j == 4))
            prism(i + j == 3 ? 7 : 5, i + j == 3 ? 10 : 6, i + j == 3 ? .595L : .005L);
        if (name == 'B') {
            const auto area = isolated_area(i, j);
            check((area > 0) == (i == 0 && j < 2), "independent B oracle parent support");
            if (area > 0)
                prism(j == 0 ? 7 : 5, j == 0 ? 10 : 6, area);
        }
        if (name == 'D' && i == 4) {
            // Integral over this layer of (4.5h - .2z - 4h) * h.
            const auto volume = hl * (.5L * hl * (z1 - z0) - .1L * (z1 * z1 - z0 * z0));
            cells.emplace(cell, Shape{6, 8, volume});
        }
        if (name == 'S' && i + j == 3)
            prism(5, 6, .5L);
    }
    return cells;
}
long double retained_volume(const Result& r) {
    std::set<Index> cut(r.cut.cut_elem_gid.begin(), r.cut.cut_elem_gid.end());
    long double total = 0;
    for (std::size_t e = 0; e < r.mesh.elem_gid.size(); ++e) {
        if (!cut.contains(r.mesh.elem_gid[e])) {
            total += box_volume(r.mesh, e);
            continue;
        }
        if (r.cut.polyhedra) {
            const auto& p = *r.cut.polyhedra;
            const auto it =
                std::find(p.parent_elem_gid.begin(), p.parent_elem_gid.end(), r.mesh.elem_gid[e]);
            check(it != p.parent_elem_gid.end(), "retained cut cell must have an exported volume");
            total += p.volume.at(static_cast<std::size_t>(it - p.parent_elem_gid.begin()));
        } else {
            // No export: use the public subcell fractions and original box volume.
            const auto it =
                std::find(r.cut.cut_elem_gid.begin(), r.cut.cut_elem_gid.end(), r.mesh.elem_gid[e]);
            const auto c = static_cast<std::size_t>(it - r.cut.cut_elem_gid.begin());
            for (Local sub = r.cut.sub_off.at(c); sub < r.cut.sub_off.at(c + 1); ++sub)
                total +=
                    box_volume(r.mesh, e) * r.cut.sub_volfrac.at(static_cast<std::size_t>(sub));
        }
    }
    return total;
}
void topology_and_volume(const Fixture& f, const Result& r, char name, long double total) {
    valid_export(r);
    const auto expected = expected_cells(f, name);
    const auto& p = *r.cut.polyhedra;
    std::set<Index> parents, kept;
    for (const auto& [cell, shape] : expected) {
        const auto gid = f.gids.at(cell);
        parents.insert(gid);
        const auto it = std::find(p.parent_elem_gid.begin(), p.parent_elem_gid.end(), gid);
        check(it != p.parent_elem_gid.end(), "expected cut parent must be exported");
        const auto c = static_cast<std::size_t>(it - p.parent_elem_gid.begin());
        check(static_cast<std::size_t>(p.poly_off[c + 1] - p.poly_off[c]) == shape.faces &&
                  vertices(p, c).size() == shape.vertices,
              "exact face/distinct referenced vertex counts for parent " + std::to_string(gid));
        near(p.volume[c], shape.volume, "per-polyhedron volume gid=" + std::to_string(gid));
    }
    check(std::set<Index>(p.parent_elem_gid.begin(), p.parent_elem_gid.end()) == parents &&
              p.parent_elem_gid.size() == parents.size(),
          "exact exported cut parent GID set");
    check(std::set<Index>(r.cut.cut_elem_gid.begin(), r.cut.cut_elem_gid.end()) == parents &&
              r.cut.cut_elem_gid.size() == parents.size(),
          "exact unique cut classification GIDs");
    for (const auto& [cell, gid] : f.gids) {
        const auto [i, j, k] = cell;
        (void)k;
        if ((name == 'A' && i + j <= 4) || (name == 'B' && i == 0 && j < 2) ||
            (name == 'D' && i <= 4) || (name == 'S' && i + j <= 3) || name == 'F')
            kept.insert(gid);
    }
    check(std::set<Index>(r.mesh.elem_gid.begin(), r.mesh.elem_gid.end()) == kept &&
              r.mesh.elem_gid.size() == kept.size(),
          "exact retained cell GIDs after mutable finalization");
    near(retained_volume(r), total, "total retained volume");
    std::cout << name << ": topology, parent GIDs and analytic volumes PASS (" << parents.size()
              << " cut polyhedra)\n";
}
void prism_bits(const CutPolyhedra& p, char name) {
    std::size_t mismatches = 0;
    std::string first;
    for (std::size_t c = 0; c < p.parent_elem_gid.size(); ++c) {
        const auto ids = vertices(p, c);
        Real z0 = std::numeric_limits<Real>::infinity(), z1 = -z0;
        for (const auto id : ids) {
            const auto z = p.points.at(3 * id + 2);
            z0 = std::min(z0, z);
            z1 = std::max(z1, z);
        }
        check(z1 > z0, "prism must have positive height");
        std::array<std::set<XY>, 2> xy;
        std::array<std::size_t, 2> count{};
        for (Index i = p.poly_off[c]; i < p.poly_off[c + 1]; ++i) {
            const auto face =
                index(p.poly_faces.at(static_cast<std::size_t>(i)), p.face_off.size() - 1);
            for (std::size_t side = 0; side < 2; ++side) {
                bool horizontal = true;
                std::set<XY> face_xy;
                for (Index j = p.face_off[face]; j < p.face_off[face + 1]; ++j) {
                    const auto v = point(
                        p.points,
                        index(p.face_conn.at(static_cast<std::size_t>(j)), p.points.size() / 3));
                    horizontal &= bits(v[2]) == bits(side == 0 ? z0 : z1);
                    face_xy.insert({bits(v[0]), bits(v[1])});
                }
                if (horizontal) {
                    ++count[side];
                    xy[side] = std::move(face_xy);
                }
            }
        }
        check(count[0] == 1 && count[1] == 1, "exactly one bottom and one top face");
        if (xy[0] != xy[1]) {
            ++mismatches;
            if (first.empty()) {
                std::ostringstream out;
                out << name << " bottom/top XY bits mismatch: gid=" << p.parent_elem_gid[c];
                for (std::size_t side = 0; side < 2; ++side) {
                    out << (side == 0 ? " bottom-only=" : " top-only=");
                    for (const auto& v : xy[side])
                        if (!xy[1 - side].contains(v))
                            out << "(0x" << std::hex << v[0] << ",0x" << v[1] << std::dec << ')';
                }
                first = out.str();
            }
        }
    }
    check(mismatches == 0, first + "; mismatched polyhedra=" + std::to_string(mismatches));
}
void shared_edge(const Fixture& f, const CutPolyhedra& p) {
    std::size_t matched = 0;
    for (std::size_t k = 0; k < 3; ++k) {
        std::array<std::set<XYZ>, 2> sides;
        for (std::size_t side = 0; side < 2; ++side) {
            const auto gid = f.gids.at({side, 3, k});
            const auto it = std::find(p.parent_elem_gid.begin(), p.parent_elem_gid.end(), gid);
            check(it != p.parent_elem_gid.end(), "shared-face cut parent present");
            const auto c = static_cast<std::size_t>(it - p.parent_elem_gid.begin());
            std::size_t selected = 0;
            for (const auto id : vertices(p, c)) {
                const auto v = point(p.points, id);
                const bool grid_y = std::any_of(f.mesh.axes[1].begin(),
                                                f.mesh.axes[1].end(),
                                                [&](Real y) { return bits(y) == bits(v[1]); });
                if (bits(v[0]) == bits(f.mesh.axes[0][1]) && !grid_y &&
                    (bits(v[2]) == bits(f.mesh.axes[2][k]) ||
                     bits(v[2]) == bits(f.mesh.axes[2][k + 1]))) {
                    ++selected;
                    sides[side].insert({bits(v[0]), bits(v[1]), bits(v[2])});
                }
            }
            check(selected == 2 && sides[side].size() == 2,
                  "C each shared-face side has exactly two distinct intersection vertices");
            for (const auto z : {f.mesh.axes[2][k], f.mesh.axes[2][k + 1]})
                check(std::count_if(sides[side].begin(),
                                    sides[side].end(),
                                    [&](const XYZ& v) { return v[2] == bits(z); }) == 1,
                      "C shared intersections cover both layer endpoints");
        }
        check(sides[0] == sides[1],
              "C shared-face XYZ bits mismatch in layer " + std::to_string(k));
        matched += sides[0].size();
    }
    check(matched == 6, "C six shared intersection pairs must match");
}
template <class T>
void same_array(const std::vector<T>& a, const std::vector<T>& b, const char* field) {
    check(a.size() == b.size(), std::string("E array size: ") + field);
    for (std::size_t i = 0; i < a.size(); ++i) {
        bool equal;
        if constexpr (std::is_floating_point_v<T>)
            equal = std::bit_cast<std::uint64_t>(a[i]) == std::bit_cast<std::uint64_t>(b[i]);
        else
            equal = a[i] == b[i];
        check(equal,
              std::string("E raw array bits/order: ") + field + "[" + std::to_string(i) + "]");
    }
}
void deterministic(const CutPolyhedra& a, const CutPolyhedra& b) {
#define SAME(field) same_array(a.field, b.field, #field)
    SAME(points);
    SAME(point_xi);
    SAME(point_parent_elem);
    SAME(face_conn);
    SAME(face_off);
    SAME(poly_faces);
    SAME(poly_off);
    SAME(parent_elem_gid);
    SAME(body);
    SAME(layer_id);
    SAME(material_id);
    SAME(cell_kind);
    SAME(volume);
    SAME(volfrac_ref);
#undef SAME
}
void resources(std::chrono::steady_clock::time_point start) {
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    struct rusage ru{};
    check(getrusage(RUSAGE_SELF, &ru) == 0, "getrusage must succeed");
    check(ru.ru_maxrss > 0, "peak RSS must be positive");
#if defined(__APPLE__)
    const auto mib = static_cast<long double>(ru.ru_maxrss) / (1024 * 1024);
#elif defined(__linux__)
    const auto mib = static_cast<long double>(ru.ru_maxrss) / 1024;
#else
#error "cut_clip_edge_canonical requires macOS or Linux peak RSS units"
#endif
    std::cout << "resources: elapsed=" << seconds.count() << " s, peak RSS=" << mib << " MiB\n";
    check(seconds.count() <= 30, "complete acceptance test must take at most 30 seconds");
    check(mib <= 256, "peak RSS must be at most 256 MiB");
}
} // namespace

int main() {
    return sp5::run([] {
        const auto start = std::chrono::steady_clock::now();
        const auto f = fixture();
        const auto a = build(f, geometry(f, 'A'));
        const auto b = build(f, geometry(f, 'B'));
        std::size_t failures = 0;
        const auto run = [&](const char* name, const std::function<void()>& test) {
            try {
                test();
                std::cout << "PASS " << name << '\n';
            } catch (const std::exception& e) {
                ++failures;
                std::cerr << "FAIL " << name << ": " << e.what() << '\n';
            }
        };
        // Run A and B independently: one RED must not hide the other reproduction.
        run("A", [&] {
            topology_and_volume(f, a, 'A', 8.405L * hl * hl * 1.5e-4L);
            prism_bits(*a.cut.polyhedra, 'A');
        });
        run("B", [&] {
            long double area = 0;
            for (std::size_t i = 0; i < 8; ++i)
                for (std::size_t j = 0; j < 8; ++j)
                    area += isolated_area(i, j);
            topology_and_volume(f, b, 'B', area * hl * hl * 1.5e-4L);
            prism_bits(*b.cut.polyhedra, 'B');
        });
        run("C", [&] { shared_edge(f, *a.cut.polyhedra); });
        run("D", [&] {
            const auto d = build(f, geometry(f, 'D'));
            topology_and_volume(f, d, 'D', 8.0L * (4.5L * 1.5L - .1L * 1.5L * 1.5L) * hl * hl * hl);
        });
        run("E", [&] {
            const auto a2 = build(f, geometry(f, 'A'));
            const auto b2 = build(f, geometry(f, 'B'));
            deterministic(*a.cut.polyhedra, *a2.cut.polyhedra);
            deterministic(*b.cut.polyhedra, *b2.cut.polyhedra);
        });
        run("full retention", [&] {
            const auto full = build(f, geometry(f, 'F'));
            topology_and_volume(f, full, 'F', 64 * hl * hl * 1.5e-4L);
            const auto& p = *full.cut.polyhedra;
            check(p.points.empty() && p.point_xi.empty() && p.point_parent_elem.empty() &&
                      p.face_conn.empty() && p.poly_faces.empty() &&
                      p.face_off == std::vector<Index>{0} && p.poly_off == std::vector<Index>{0},
                  "fully retained mesh must have empty export connectivity");
        });
        run("on-plane vertices", [&] {
            const auto snapped = build(f, geometry(f, 'S'));
            topology_and_volume(f, snapped, 'S', 8 * hl * hl * 1.5e-4L);
            prism_bits(*snapped.cut.polyhedra, 'S');
        });
        run("inclusive snap threshold", [&] {
            const CutOptions options;
            const CutGeometry g{{Plane{f.body, {-1, 0, 0}, -options.snap_phi}}};
            check(bits(-g.planes[0].d) == bits(options.snap_phi),
                  "origin phi must equal snap threshold exactly");
            const auto snapped = build(f, g);
            topology_and_volume(f, snapped, 'F', 64 * hl * hl * 1.5e-4L);
            check(snapped.mesh.elem_gid.size() == 192, "inclusive snap retains all 192 cells");
        });
        run("export disabled", [&] {
            const auto disabled = build(f, geometry(f, 'A'), false);
            check(!disabled.cut.polyhedra, "export disabled must leave polyhedra absent");
            same_array(a.cut.cut_elem_gid, disabled.cut.cut_elem_gid, "cut_elem_gid");
            same_array(a.cut.cut_elem, disabled.cut.cut_elem, "cut_elem");
            same_array(a.mesh.elem_gid, disabled.mesh.elem_gid, "retained elem_gid");
            near(retained_volume(disabled), retained_volume(a), "export option retained volume");
            near(retained_volume(disabled),
                 8.405L * hl * hl * 1.5e-4L,
                 "export disabled analytic retained volume");
        });
        run("resources", [&] { resources(start); });
        check(failures == 0, std::to_string(failures) + " acceptance case(s) failed");
    });
}
