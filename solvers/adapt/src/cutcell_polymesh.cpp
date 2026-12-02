#include "chipcae/adapt/cutcell/polymesh.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace chipcae::adapt::cutcell {
namespace {
using Polygon = std::vector<Vec3>;
using Polyhedron = std::vector<Polygon>;
using Key = std::array<std::int64_t, 3>;
Key key(const Vec3& x, double snap) {
    Key k{};
    for (std::size_t d = 0; d < 3; ++d)
        k[d] = std::llround(x[d] / snap);
    return k;
}
Vec3 mean(const Polygon& p) {
    Vec3 c{};
    for (const auto& x : p)
        c = c + x;
    return c / static_cast<double>(p.size());
}
std::pair<double, Vec3> moments(const Polyhedron& poly) {
    Vec3 origin{};
    std::size_t n = 0;
    for (const auto& face : poly)
        for (const auto& x : face) {
            origin = origin + x;
            ++n;
        }
    origin = origin / static_cast<double>(n);
    double v = 0;
    Vec3 m{};
    for (const auto& f : poly)
        for (std::size_t j = 1; j + 1 < f.size(); ++j) {
            const double dv = dot(f[0] - origin, cross(f[j] - origin, f[j + 1] - origin)) / 6;
            v += dv;
            m = m + (origin + f[0] + f[j] + f[j + 1]) * (dv / 4);
        }
    return {v, m / v};
}
Polygon rectangle(std::size_t axis,
                  double coordinate,
                  std::size_t u,
                  std::size_t v,
                  double lo_u,
                  double hi_u,
                  double lo_v,
                  double hi_v,
                  int sign) {
    Polygon p(4);
    for (auto& x : p)
        x[axis] = coordinate;
    p[0][u] = lo_u;
    p[0][v] = lo_v;
    p[1][u] = hi_u;
    p[1][v] = lo_v;
    p[2][u] = hi_u;
    p[2][v] = hi_v;
    p[3][u] = lo_u;
    p[3][v] = hi_v;
    if (sign < 0)
        std::reverse(p.begin(), p.end());
    return p;
}
std::vector<Polyhedron> boxes(const Background& bg) {
    const auto& leaves = bg.leaves();
    std::vector<Polyhedron> result(leaves.size());
    for (std::size_t i = 0; i < leaves.size(); ++i) {
        const auto& a = leaves[i].box;
        for (std::size_t d = 0; d < 3; ++d)
            for (int sign : {-1, 1}) {
                const double coord = sign < 0 ? a.lower[d] : a.upper[d];
                const std::size_t u = (d + 1) % 3, v = (d + 2) % 3;
                if (coord == (sign < 0 ? bg.domain().lower[d] : bg.domain().upper[d])) {
                    result[i].push_back(rectangle(
                        d, coord, u, v, a.lower[u], a.upper[u], a.lower[v], a.upper[v], sign));
                    continue;
                }
                for (std::size_t j = 0; j < leaves.size(); ++j) {
                    if (i == j)
                        continue;
                    const auto& b = leaves[j].box;
                    if (coord != (sign < 0 ? b.upper[d] : b.lower[d]))
                        continue;
                    const double lu = std::max(a.lower[u], b.lower[u]),
                                 hu = std::min(a.upper[u], b.upper[u]);
                    const double lv = std::max(a.lower[v], b.lower[v]),
                                 hv = std::min(a.upper[v], b.upper[v]);
                    if (hu > lu && hv > lv)
                        result[i].push_back(rectangle(d, coord, u, v, lu, hu, lv, hv, sign));
                }
            }
    }
    // All axis-aligned edge/corner hanging vertices, including neighbours which do not share a
    // face.
    std::array<std::map<std::array<double, 2>, std::set<double>>, 3> lines;
    for (const auto& poly : result)
        for (const auto& face : poly)
            for (const auto& x : face)
                for (std::size_t d = 0; d < 3; ++d)
                    lines[d][{x[(d + 1) % 3], x[(d + 2) % 3]}].insert(x[d]);
    for (auto& poly : result)
        for (auto& face : poly) {
            Polygon expanded;
            for (std::size_t j = 0; j < face.size(); ++j) {
                const auto& a = face[j];
                const auto& b = face[(j + 1) % face.size()];
                expanded.push_back(a);
                std::size_t d = 0;
                while (d < 3 && a[d] == b[d])
                    ++d;
                if (d == 3)
                    continue;
                const auto& values = lines[d].at({a[(d + 1) % 3], a[(d + 2) % 3]});
                std::vector<double> between;
                for (auto it = values.upper_bound(std::min(a[d], b[d]));
                     it != values.end() && *it < std::max(a[d], b[d]);
                     ++it)
                    between.push_back(*it);
                if (a[d] > b[d])
                    std::reverse(between.begin(), between.end());
                for (double t : between) {
                    auto x = a;
                    x[d] = t;
                    expanded.push_back(x);
                }
            }
            face = std::move(expanded);
        }
    return result;
}
Vec3 intersection(Vec3 a, Vec3 b, const HalfSpace& plane) {
    if (b < a)
        std::swap(a, b); // Identical arithmetic on both incident faces/cells.
    const double da = dot(plane.normal, a) - plane.offset, db = dot(plane.normal, b) - plane.offset;
    return a + (b - a) * (da / (da - db));
}
Polyhedron clip(const Polyhedron& poly, const HalfSpace& plane, double tolerance, double snap) {
    Polyhedron out;
    std::map<Key, Vec3> cap;
    for (const auto& f : poly) {
        Polygon p;
        for (std::size_t j = 0; j < f.size(); ++j) {
            const auto& a = f[j];
            const auto& b = f[(j + 1) % f.size()];
            const double da = dot(plane.normal, a) - plane.offset,
                         db = dot(plane.normal, b) - plane.offset;
            if (da <= tolerance)
                p.push_back(a);
            if (std::abs(da) <= tolerance)
                cap.emplace(key(a, snap), a);
            if ((da < -tolerance && db > tolerance) || (da > tolerance && db < -tolerance)) {
                const auto x = intersection(a, b, plane);
                p.push_back(x);
                cap.emplace(key(x, snap), x);
            }
        }
        if (p.size() >= 3)
            out.push_back(std::move(p));
    }
    if (cap.size() >= 3) {
        Polygon p;
        for (const auto& [k, x] : cap) {
            (void)k;
            p.push_back(x);
        }
        const auto c = mean(p);
        Vec3 axis{};
        std::size_t d = 0;
        for (std::size_t j = 1; j < 3; ++j)
            if (std::abs(plane.normal[j]) < std::abs(plane.normal[d]))
                d = j;
        axis[d] = 1;
        const auto u = cross(axis, plane.normal) / norm(cross(axis, plane.normal));
        const auto v = cross(plane.normal, u);
        std::sort(p.begin(), p.end(), [&](const auto& a, const auto& b) {
            return std::atan2(dot(a - c, v), dot(a - c, u)) <
                   std::atan2(dot(b - c, v), dot(b - c, u));
        });
        out.push_back(std::move(p));
    }
    return out;
}
void face_geometry(Face& f, const std::vector<Vec3>& vertices) {
    Vec3 area_vector{}, moment{};
    double area = 0;
    const auto& a = vertices[f.vertices[0]];
    for (std::size_t j = 1; j + 1 < f.vertices.size(); ++j) {
        const auto& b = vertices[f.vertices[j]];
        const auto& c = vertices[f.vertices[j + 1]];
        const auto av = cross(b - a, c - a) * .5;
        const double da = norm(av);
        area_vector = area_vector + av;
        area += da;
        moment = moment + (a + b + c) * (da / 3);
    }
    f.area = area;
    f.normal = area_vector / norm(area_vector);
    f.centroid = moment / area;
}
struct PieceFace {
    std::vector<std::size_t> vertices, owners;
};
std::vector<PieceFace> piece_faces(const std::vector<Piece>& pieces) {
    std::map<std::vector<std::size_t>, std::size_t> index;
    std::vector<PieceFace> faces;
    for (std::size_t c = 0; c < pieces.size(); ++c)
        for (const auto& p : pieces[c].polygons) {
            auto sorted = p;
            std::sort(sorted.begin(), sorted.end());
            const auto [it, added] = index.emplace(sorted, faces.size());
            if (added)
                faces.push_back({p, {}});
            faces[it->second].owners.push_back(c);
        }
    return faces;
}
} // namespace
Result<Mesh> build_mesh(const Background& bg, const Geometry& geometry, double theta) {
    const auto valid = geometry.validate();
    if (!valid)
        return {std::nullopt, valid.error};
    if (!std::isfinite(theta) || theta < 0 || theta >= 1)
        return {std::nullopt, "invalid merge fraction"};
    if (bg.domain().lower != geometry.domain.lower || bg.domain().upper != geometry.domain.upper)
        return {std::nullopt, "background/geometry domain mismatch"};
    Mesh mesh;
    mesh.domain = geometry.domain;
    mesh.background = bg;
    const double length = norm(mesh.domain.upper - mesh.domain.lower), snap = 1e-12 * length;
    const double tolerance = 32 * std::numeric_limits<double>::epsilon() * length;
    const auto initial = boxes(bg);
    const auto planes = geometry.cutting_planes();
    std::map<Key, std::size_t> vertex_index;
    for (std::size_t l = 0; l < initial.size(); ++l) {
        std::vector<Polyhedron> pieces{initial[l]};
        for (const auto& plane : planes) {
            std::vector<Polyhedron> output;
            for (auto& p : pieces) {
                double lo = std::numeric_limits<double>::infinity(), hi = -lo;
                for (const auto& f : p)
                    for (const auto& x : f) {
                        const double d = dot(plane.normal, x) - plane.offset;
                        lo = std::min(lo, d);
                        hi = std::max(hi, d);
                    }
                if (lo >= -tolerance || hi <= tolerance)
                    output.push_back(std::move(p));
                else {
                    output.push_back(clip(p, plane, tolerance, snap));
                    output.push_back(clip(p, {-plane.normal, -plane.offset}, tolerance, snap));
                }
            }
            pieces = std::move(output);
        }
        for (const auto& p : pieces) {
            const auto [v, c] = moments(p);
            if (!std::isfinite(v) || !(v > 0))
                return {std::nullopt, "degenerate or inverted clipped piece"};
            const int material = geometry.material_at(c);
            if (!material)
                continue;
            Piece piece{bg.leaves()[l].id, material, v, volume(bg.leaves()[l].box), c, {}};
            for (const auto& f : p) {
                std::vector<std::size_t> ids;
                for (const auto& x : f) {
                    const auto [it, added] =
                        vertex_index.emplace(key(x, snap), mesh.vertices.size());
                    if (added)
                        mesh.vertices.push_back(x);
                    if (ids.empty() || ids.back() != it->second)
                        ids.push_back(it->second);
                }
                if (ids.size() > 1 && ids.front() == ids.back())
                    ids.pop_back();
                if (ids.size() >= 3)
                    piece.polygons.push_back(std::move(ids));
            }
            mesh.pieces.push_back(std::move(piece));
        }
    }
    if (mesh.pieces.empty())
        return {std::nullopt, "cut geometry contains no material"};
    const auto faces = piece_faces(mesh.pieces);
    for (const auto& f : faces)
        if (f.owners.size() > 2)
            return {std::nullopt, "nonmanifold cut face"};
    std::vector<std::size_t> parent(mesh.pieces.size());
    std::iota(parent.begin(), parent.end(), 0);
    const auto root = [&](std::size_t c) {
        while (parent[c] != c)
            c = parent[c];
        return c;
    };
    const auto aggregate = [&] {
        std::map<std::size_t, Cell> cells;
        std::map<std::size_t, std::map<std::uint64_t, double>> backgrounds;
        for (std::size_t i = 0; i < mesh.pieces.size(); ++i) {
            const auto r = root(i);
            const auto& p = mesh.pieces[i];
            auto& c = cells[r];
            c.material = p.material;
            c.volume += p.volume;
            c.centroid = c.centroid + p.centroid * p.volume;
            c.pieces.push_back(i);
            backgrounds[r].emplace(p.leaf, p.background_volume);
        }
        for (auto& [r, c] : cells) {
            c.centroid = c.centroid / c.volume;
            for (const auto& [id, v] : backgrounds[r]) {
                c.leaves.push_back(id);
                c.background_volume += v;
            }
        }
        return cells;
    };
    while (theta > 0) {
        const auto cells = aggregate();
        bool merged = false;
        for (const auto& [r, c] : cells) {
            if (c.volume >= theta * c.background_volume)
                continue;
            std::map<std::size_t, double> neighbours;
            for (const auto& f : faces)
                if (f.owners.size() == 2) {
                    auto a = root(f.owners[0]), b = root(f.owners[1]);
                    if (a == b)
                        continue;
                    if (b == r)
                        std::swap(a, b);
                    if (a != r || cells.at(b).material != c.material)
                        continue;
                    Face face;
                    face.vertices = f.vertices;
                    face_geometry(face, mesh.vertices);
                    neighbours[b] += face.area;
                }
            std::optional<std::size_t> best;
            double best_area = 0;
            bool best_large = false;
            for (const auto& [other, area] : neighbours) {
                const auto& n = cells.at(other);
                const bool large = n.volume >= theta * n.background_volume;
                if (!best || (large && !best_large) || (large == best_large && area > best_area)) {
                    best = other;
                    best_area = area;
                    best_large = large;
                }
            }
            if (best) {
                parent[std::max(r, *best)] = std::min(r, *best);
                ++mesh.merged_count;
                merged = true;
                break;
            }
        }
        if (!merged)
            break;
    }
    auto cells = aggregate();
    std::map<std::size_t, std::size_t> cell_index;
    for (auto& [r, c] : cells) {
        if (c.volume < theta * c.background_volume)
            ++mesh.isolated_small_count;
        cell_index[r] = mesh.cells.size();
        mesh.cells.push_back(std::move(c));
    }
    for (const auto& f : faces) {
        const auto a = cell_index.at(root(f.owners[0]));
        if (f.owners.size() == 2 && a == cell_index.at(root(f.owners[1])))
            continue;
        Face face;
        face.vertices = f.vertices;
        face.owners.push_back(a);
        if (f.owners.size() == 2)
            face.owners.push_back(cell_index.at(root(f.owners[1])));
        if (face.owners.size() == 2 && face.owners[1] < face.owners[0]) {
            std::reverse(face.vertices.begin(), face.vertices.end());
            std::swap(face.owners[0], face.owners[1]);
        }
        face_geometry(face, mesh.vertices);
        if (!std::isfinite(face.area) || !(face.area > 0))
            return {std::nullopt, "degenerate cut face"};
        const auto id = mesh.faces.size();
        for (std::size_t j = 0; j < face.owners.size(); ++j)
            mesh.cells[face.owners[j]].faces.push_back({id, j == 0 ? 1 : -1});
        mesh.faces.push_back(std::move(face));
    }
    for (auto& c : mesh.cells) {
        std::set<std::size_t> vertices;
        for (const auto ref : c.faces)
            for (auto id : mesh.faces[ref.face].vertices)
                vertices.insert(id);
        c.vertices.assign(vertices.begin(), vertices.end());
    }
    return {std::move(mesh), {}};
}
std::uint64_t fingerprint(const Mesh& mesh) {
    std::uint64_t h = 14695981039346656037ULL;
    const auto add = [&](std::uint64_t x) {
        for (unsigned b = 0; b < 8; ++b) {
            h ^= (x >> (b * 8)) & 255;
            h *= 1099511628211ULL;
        }
    };
    for (const auto& x : mesh.vertices)
        for (double v : x)
            add(std::bit_cast<std::uint64_t>(v));
    for (const auto& p : mesh.pieces) {
        add(p.leaf);
        add(static_cast<std::uint64_t>(p.material));
        for (const auto& f : p.polygons) {
            add(f.size());
            for (auto v : f)
                add(v);
        }
    }
    for (const auto& f : mesh.faces) {
        add(f.vertices.size());
        for (auto v : f.vertices)
            add(v);
        for (auto c : f.owners)
            add(c);
    }
    return h;
}
Result<Mesh> PolyhedralRefiner::refine(const Mesh&, std::span<const std::size_t>) const {
    return {std::nullopt,
            "not implemented: polyhedral direct refinement (Zhiwei 14:10: cut-cell path first)"};
}
} // namespace chipcae::adapt::cutcell
