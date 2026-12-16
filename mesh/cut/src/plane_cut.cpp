#include "chipcae/mesh/cut/plane_cut.hpp"

#include "chipcae/mesh/background/activation.hpp"
#include "chipcae/mesh/cut/detail/convex_pieces.hpp"
#include "chipcae/mesh/cut/detail/plane_cut_union.hpp"
#include "chipcae/mesh/cut/outline_cut.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <numeric>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
namespace chipcae::mesh::cut {
namespace {
using V = std::array<Real, 3>;
struct SimplexPoint {
    std::array<Real, 4> l;
    Real w;
};
// Jacobi P_n^(alpha,0) on [-1,1], with its derivative.
std::pair<Real, Real> jacobi(int n, int alpha, Real x) {
    Real p = 1, dp = 0, q = 0, dq = 0;
    for (int k = 1; k <= n; ++k) {
        Real t, dt;
        if (k == 1) {
            t = (alpha + (alpha + 2) * x) / 2;
            dt = Real(alpha + 2) / 2;
        } else {
            Real h = 2 * k + alpha;
            Real a = (h - 1) * (h * (h - 2) * x + alpha * alpha);
            Real da = (h - 1) * h * (h - 2);
            Real b = 2 * (k + alpha - 1) * (k - 1) * h;
            Real c = 2 * k * (k + alpha) * (h - 2);
            t = (a * p - b * q) / c;
            dt = (da * p + a * dp - b * dq) / c;
        }
        q = p;
        dq = dp;
        p = t;
        dp = dt;
    }
    return {p, dp};
}
// Shifted Gauss-Jacobi: integrates (1-u)^alpha on [0,1]. alpha=0 is Legendre.
Expected<std::vector<std::pair<Real, Real>>> gauss01(int n, int alpha = 0) {
    std::vector<Real> bounds{-1};
    if (n > 1) {
        auto inner = gauss01(n - 1, alpha);
        if (!inner)
            return inner.error();
        for (auto [u, w] : inner.value())
            bounds.push_back(2 * u - 1);
    }
    bounds.push_back(1);
    std::vector<std::pair<Real, Real>> out;
    for (int i = 0; i < n; ++i) {
        Real lo = bounds[i], hi = bounds[i + 1], x = (lo + hi) / 2;
        Real plo = jacobi(n, alpha, lo).first;
        bool converged = false;
        for (int iteration = 0; iteration < 100; ++iteration) {
            auto [p, dp] = jacobi(n, alpha, x);
            Real dx = p / dp;
            if (std::abs(dx) <=
                4 * std::numeric_limits<Real>::epsilon() * std::max(Real(1), std::abs(x))) {
                x -= dx;
                converged = true;
                break;
            }
            if ((p > 0) == (plo > 0)) {
                lo = x;
                plo = p;
            } else
                hi = x;
            Real next = x - dx;
            x = next > lo && next < hi ? next : (lo + hi) / 2;
        }
        if (!converged)
            return Error{"cut/quadrature", "Gauss-Jacobi root did not converge in 100 iterations"};
        auto [p, dp] = jacobi(n, alpha, x);
        // The Jacobi normalization constant cancels the shift's 2^(alpha+1).
        out.push_back({(x + 1) / 2, 1 / ((1 - x * x) * dp * dp)});
    }
    return out;
}
Expected<std::vector<SimplexPoint>> tetra_rule(int degree) {
    int n = degree / 2 + 1;
    auto gu = gauss01(n, 2), gv = gauss01(n, 1), gz = gauss01(n);
    if (!gu)
        return gu.error();
    if (!gv)
        return gv.error();
    if (!gz)
        return gz.error();
    std::vector<SimplexPoint> out;
    for (auto [u, wu] : gu.value())
        for (auto [v, wv] : gv.value())
            for (auto [z, wz] : gz.value())
                out.push_back({{(1 - u) * (1 - v) * (1 - z), u, (1 - u) * v, (1 - u) * (1 - v) * z},
                               wu * wv * wz});
    return out;
}
struct TriPoint {
    std::array<Real, 3> l;
    Real w;
};
Expected<std::vector<TriPoint>> triangle_rule(int degree) {
    int n = degree / 2 + 1;
    auto gu = gauss01(n, 1), gv = gauss01(n);
    if (!gu)
        return gu.error();
    if (!gv)
        return gv.error();
    std::vector<TriPoint> out;
    for (auto [u, wu] : gu.value())
        for (auto [v, wv] : gv.value())
            out.push_back({{(1 - u) * (1 - v), u, (1 - u) * v}, wu * wv});
    return out;
}
using Polygon = std::vector<V>;
V add(V a, V b) {
    for (int i = 0; i < 3; ++i)
        a[i] += b[i];
    return a;
}
V sub(V a, V b) {
    for (int i = 0; i < 3; ++i)
        a[i] -= b[i];
    return a;
}
V mul(V a, Real s) {
    for (auto& v : a)
        v *= s;
    return a;
}
Real dot(V a, V b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
V cross(V a, V b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
Real norm(V a) {
    return std::sqrt(dot(a, a));
}
using Source = std::array<Index, 3>;
constexpr Source hex_source{-1, -1, -1};
struct Face {
    Polygon p;
    V normal;
    bool embedded = false;
    Source source = hex_source;
};
std::vector<Face>
clip(std::vector<Face> faces, V n, Real d, Real snap, Source source = hex_source) {
    std::vector<Face> out;
    Polygon cap;
    auto phi = [&](V p) {
        auto f = dot(n, p) - d;
        return std::abs(f) <= snap ? Real(0) : f;
    };
    bool negative = false, positive = false;
    for (const auto& f : faces)
        for (auto p : f.p) {
            negative |= phi(p) < 0;
            positive |= phi(p) > 0;
        }
    if (!positive)
        return faces;
    if (!negative)
        return {};
    for (const auto& face : faces) {
        Polygon p;
        for (std::size_t i = 0; i < face.p.size(); ++i) {
            V a = face.p[i], b = face.p[(i + 1) % face.p.size()];
            Real pa = phi(a), pb = phi(b);
            if (pa <= 0)
                p.push_back(a);
            if ((pa < 0 && pb > 0) || (pa > 0 && pb < 0)) {
                const bool reverse = b < a;
                const auto& lo = reverse ? b : a;
                const auto& hi = reverse ? a : b;
                const auto p_lo = reverse ? pb : pa;
                const auto p_hi = reverse ? pa : pb;
                auto v = add(lo, mul(sub(hi, lo), p_lo / (p_lo - p_hi)));
                p.push_back(v);
                cap.push_back(v);
            }
            if (pa == 0)
                cap.push_back(a);
        }
        if (p.size() >= 3)
            out.push_back({p, face.normal, face.embedded, face.source});
    }
    Polygon unique;
    for (auto p : cap) {
        bool seen = false;
        for (auto q : unique)
            if (norm(sub(p, q)) <= snap)
                seen = true;
        if (!seen)
            unique.push_back(p);
    }
    if (unique.size() >= 3) {
        V center{};
        for (auto p : unique)
            center = add(center, p);
        center = mul(center, 1 / Real(unique.size()));
        V u = cross(n, std::abs(n[0]) < .9 ? V{1, 0, 0} : V{0, 1, 0});
        u = mul(u, 1 / norm(u));
        V v = cross(n, u);
        std::sort(unique.begin(), unique.end(), [&](V a, V b) {
            a = sub(a, center);
            b = sub(b, center);
            return std::atan2(dot(a, v), dot(a, u)) < std::atan2(dot(b, v), dot(b, u));
        });
        out.push_back({unique, n, true, source});
    }
    return out;
}
Real face_area(const Polygon& p) {
    V area{};
    for (std::size_t j = 1; j + 1 < p.size(); ++j)
        area = add(area, cross(sub(p[j], p[0]), sub(p[j + 1], p[0])));
    return norm(area) / 2;
}
// Union-only cleanup: the legacy clipper and its floating-point traversal stay intact.
Expected<std::vector<Face>> clean_faces(std::vector<Face> faces, Real snap) {
    Polygon points;
    std::set<std::vector<std::size_t>> seen;
    std::vector<Face> out;
    for (auto& f : faces) {
        Polygon ring;
        std::vector<std::size_t> ids;
        for (auto p : f.p) {
            auto it = std::find_if(
                points.begin(), points.end(), [&](V q) { return norm(sub(p, q)) <= snap; });
            auto id = static_cast<std::size_t>(it - points.begin());
            if (it == points.end())
                points.push_back(p);
            if (ids.empty() || ids.back() != id) {
                ids.push_back(id);
                ring.push_back(points[id]);
            }
        }
        if (ids.size() > 1 && ids.front() == ids.back()) {
            ids.pop_back();
            ring.pop_back();
        }
        const std::set<std::size_t> distinct(ids.begin(), ids.end());
        if (distinct.size() < 3 || face_area(ring) <= snap * snap)
            continue;
        if (distinct.size() != ids.size())
            return Error{"cut/union", "self-touching face ring after snap"};
        auto canonical = ids;
        std::rotate(canonical.begin(),
                    std::min_element(canonical.begin(), canonical.end()),
                    canonical.end());
        std::reverse(ids.begin(), ids.end());
        std::rotate(ids.begin(), std::min_element(ids.begin(), ids.end()), ids.end());
        canonical = std::min(canonical, ids);
        if (seen.insert(canonical).second) {
            f.p = std::move(ring);
            out.push_back(std::move(f));
        }
    }
    return out;
}
bool internal_face(const Face& face, const std::vector<detail::UnionPiece>& pieces) {
    return face.source[0] == 0 && pieces[static_cast<std::size_t>(face.source[1])]
                                      .internal[static_cast<std::size_t>(face.source[2])];
}
V face_center(const std::vector<Face>& faces) {
    V center{};
    std::size_t count = 0;
    for (const auto& f : faces)
        for (auto p : f.p) {
            center = add(center, p);
            ++count;
        }
    return count ? mul(center, 1 / Real(count)) : center;
}
Real convex_volume(const std::vector<Face>& faces) {
    auto center = face_center(faces);
    Real volume = 0;
    for (const auto& f : faces)
        for (std::size_t j = 1; j + 1 < f.p.size(); ++j)
            volume += std::abs(dot(sub(f.p[0], center),
                                   cross(sub(f.p[j], center), sub(f.p[j + 1], center)))) /
                      6;
    return volume;
}
Expected<std::vector<Plane>> normalized_planes(std::vector<Plane> planes) {
    for (auto& p : planes) {
        Real length = norm(p.n);
        if (!(length > 0) || !std::isfinite(length) || !std::isfinite(p.d))
            return Error{"cut/plane", "nonfinite or zero normal"};
        p.n = mul(p.n, 1 / length);
        p.d /= length;
    }
    return planes;
}
Expected<std::vector<Face>> clip_piece(std::vector<Face> faces,
                                       const detail::UnionPiece& piece,
                                       std::size_t k,
                                       const std::vector<Plane>& extra,
                                       BodyId body,
                                       Real clip_snap,
                                       Real physical_snap) {
    for (std::size_t i = 0; i < piece.planes.size(); ++i) {
        const auto& p = piece.planes[i];
        faces = clip(std::move(faces),
                     p.n,
                     p.d,
                     clip_snap,
                     {0, static_cast<Index>(k), static_cast<Index>(i)});
    }
    for (std::size_t j = 0; j < extra.size(); ++j) {
        const auto& p = extra[j];
        if (p.body == 0 || p.body == body)
            faces = clip(std::move(faces), p.n, p.d, clip_snap, {1, static_cast<Index>(j), -1});
    }
    return clean_faces(std::move(faces), physical_snap);
}
struct PieceBounds {
    std::array<Real, 2> lo, hi;
};
PieceBounds piece_bounds(const detail::UnionPiece& piece, Real snap) {
    const Real inf = std::numeric_limits<Real>::infinity();
    PieceBounds bounds{{inf, inf}, {-inf, -inf}};
    // Caller supplies xy-bounded pieces. Be conservative for nonvertical planes or
    // ambiguous intersections; the existing 3D clipper still decides emptiness.
    for (const auto& p : piece.planes)
        if (std::abs(p.n[2]) > 0)
            return {{-inf, -inf}, {inf, inf}};
    for (std::size_t i = 0; i < piece.planes.size(); ++i)
        for (std::size_t j = i + 1; j < piece.planes.size(); ++j) {
            const auto& a = piece.planes[i];
            const auto& b = piece.planes[j];
            Real det = a.n[0] * b.n[1] - a.n[1] * b.n[0];
            if (std::abs(det) <= 32 * std::numeric_limits<Real>::epsilon())
                continue;
            V p{(a.d * b.n[1] - a.n[1] * b.d) / det, (a.n[0] * b.d - a.d * b.n[0]) / det, 0};
            bool inside = true;
            for (const auto& plane : piece.planes)
                inside &= dot(plane.n, p) - plane.d <= snap;
            if (inside)
                for (int axis = 0; axis < 2; ++axis) {
                    bounds.lo[axis] = std::min(bounds.lo[axis], p[axis]);
                    bounds.hi[axis] = std::max(bounds.hi[axis], p[axis]);
                }
        }
    if (!std::isfinite(bounds.lo[0]))
        return {{-inf, -inf}, {inf, inf}};
    return bounds;
}
// Prepared pieces use I10's zero-body planes; the public target key stays in
// this map, so a region can never become a common outline constraint.
using BodyPieces = std::map<BodyId, std::vector<detail::UnionPiece>>;

using WidePoint = std::array<long double, 2>;
using WideRing = std::vector<WidePoint>;

long double plane_distance(const Plane& plane, WidePoint p) {
    return plane.n[0] * p[0] + plane.n[1] * p[1] - plane.d;
}

long double plane_scale(const Plane& plane, WidePoint p) {
    const auto evaluated =
        std::abs(plane.n[0] * p[0]) + std::abs(plane.n[1] * p[1]) + std::abs(plane.d);
    const auto normal = std::abs(static_cast<long double>(plane.n[0])) +
                        std::abs(static_cast<long double>(plane.n[1]));
    // A reconstructed vertex can suffer cancellation in a zero coordinate.
    // Include the other coordinate even when this plane's corresponding normal
    // component vanishes, and retain a nonzero plane scale at the origin.
    const auto scale = std::max(evaluated, normal * std::max(std::abs(p[0]), std::abs(p[1])));
    return scale > 0 ? scale : normal;
}

// Reconstruct a bounded xy intersection from the supplied half-spaces, never
// from PieceUnion::ring. An empty ring is a supported zero-area intersection;
// nullopt denotes unsupported or unbounded geometry and keeps the I10 path.
std::optional<WideRing> halfspace_ring(const std::vector<Plane>& planes) {
    constexpr auto eps = 64 * std::numeric_limits<long double>::epsilon();
    if (planes.empty())
        return std::nullopt;
    for (const auto& a : planes) {
        if (a.n[2] != 0)
            return std::nullopt;
        bool positive = false, negative = false;
        for (const auto& b : planes) {
            const long double turn = static_cast<long double>(a.n[0]) * b.n[1] -
                                     static_cast<long double>(a.n[1]) * b.n[0];
            // Only exactly parallel normals have zero turn. A small nonzero
            // turn can still close a bounded polygon and is solved below in
            // long double, just like every other nonparallel pair.
            positive |= turn > 0;
            negative |= turn < 0;
        }
        // Neither direction tangent to a constraint may be a recession ray.
        if (!positive || !negative)
            return std::nullopt;
    }
    WideRing points;
    for (std::size_t i = 0; i < planes.size(); ++i)
        for (std::size_t j = i + 1; j < planes.size(); ++j) {
            const auto& a = planes[i];
            const auto& b = planes[j];
            const long double det = static_cast<long double>(a.n[0]) * b.n[1] -
                                    static_cast<long double>(a.n[1]) * b.n[0];
            if (det == 0)
                continue;
            const WidePoint p{
                (static_cast<long double>(a.d) * b.n[1] - static_cast<long double>(a.n[1]) * b.d) /
                    det,
                (static_cast<long double>(a.n[0]) * b.d - static_cast<long double>(a.d) * b.n[0]) /
                    det};
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]))
                return std::nullopt;
            bool inside = true;
            for (const auto& plane : planes)
                inside &= plane_distance(plane, p) <= eps * plane_scale(plane, p);
            if (inside)
                points.push_back(p);
        }
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() < 3)
        return WideRing{};
    const auto turn = [](WidePoint a, WidePoint b, WidePoint c) {
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    };
    WideRing hull;
    for (const auto& p : points) {
        while (hull.size() >= 2 && turn(hull[hull.size() - 2], hull.back(), p) <= 0)
            hull.pop_back();
        hull.push_back(p);
    }
    const auto lower = hull.size();
    for (auto it = points.rbegin() + 1; it != points.rend(); ++it) {
        while (hull.size() > lower && turn(hull[hull.size() - 2], hull.back(), *it) <= 0)
            hull.pop_back();
        hull.push_back(*it);
    }
    hull.pop_back();
    return hull;
}

long double ring_area(const WideRing& ring) {
    long double area = 0;
    for (std::size_t i = 1; i + 1 < ring.size(); ++i)
        area += (ring[i][0] - ring[0][0]) * (ring[i + 1][1] - ring[0][1]) -
                (ring[i][1] - ring[0][1]) * (ring[i + 1][0] - ring[0][0]);
    return area / 2;
}

// I11 alone requires convex split arrays to match legacy quadrature order.
// External constraints define a candidate convex solid. Containment, disjoint
// piece interiors and equal area certify coverage; a concavity, gap, overlap or
// unsupported geometry conservatively retains the original piece traversal.
std::optional<detail::UnionPiece>
canonical_convex_union(const std::vector<detail::UnionPiece>& pieces) {
    std::vector<Plane> exterior;
    std::vector<WideRing> rings;
    long double area = 0;
    for (const auto& piece : pieces) {
        auto ring = halfspace_ring(piece.planes);
        if (!ring || !(ring_area(*ring) > 0))
            return std::nullopt;
        area += ring_area(*ring);
        rings.push_back(std::move(*ring));
        for (std::size_t i = 0; i < piece.planes.size(); ++i)
            if (!piece.internal[i])
                exterior.push_back(piece.planes[i]);
    }
    auto boundary = halfspace_ring(exterior);
    if (!boundary || !(ring_area(*boundary) > 0))
        return std::nullopt;
    constexpr auto eps = 64 * std::numeric_limits<Real>::epsilon();
    for (const auto& ring : rings)
        for (const auto& p : ring)
            for (const auto& plane : exterior)
                if (plane_distance(plane, p) > eps * plane_scale(plane, p))
                    return std::nullopt;
    const auto tolerance = eps * std::max(area, ring_area(*boundary));
    if (std::abs(area - ring_area(*boundary)) > tolerance)
        return std::nullopt;
    for (std::size_t i = 0; i < pieces.size(); ++i)
        for (std::size_t j = i + 1; j < pieces.size(); ++j) {
            auto planes = pieces[i].planes;
            planes.insert(planes.end(), pieces[j].planes.begin(), pieces[j].planes.end());
            const auto overlap = halfspace_ring(planes);
            if (!overlap)
                return std::nullopt;
            if (overlap->empty())
                continue;
            if (ring_area(*overlap) > tolerance)
                return std::nullopt;
        }
    detail::UnionPiece canonical;
    for (std::size_t i = 0; i < boundary->size(); ++i) {
        const auto& a = (*boundary)[i];
        const auto& b = (*boundary)[(i + 1) % boundary->size()];
        const Plane* support = nullptr;
        for (const auto& plane : exterior) {
            const auto on_plane = [&](WidePoint p) {
                return std::abs(plane_distance(plane, p)) <= eps * plane_scale(plane, p);
            };
            if (on_plane(a) && on_plane(b) &&
                (!support || std::tie(plane.n, plane.d) < std::tie(support->n, support->d)))
                support = &plane;
        }
        if (!support)
            return std::nullopt;
        if (canonical.planes.empty() || canonical.planes.back().n != support->n ||
            canonical.planes.back().d != support->d)
            canonical.planes.push_back(*support);
    }
    if (canonical.planes.size() < 3)
        return std::nullopt;
    canonical.internal.resize(canonical.planes.size(), false);
    return canonical;
}

std::string body_name(const HexMeshArrays& mesh, BodyId body) {
    for (const auto& [name, id] : mesh.attr_table.bodies)
        if (id == body)
            return name;
    return std::to_string(body);
}

Expected<BodyPieces> prepare_body_pieces(const HexMeshArrays& mesh,
                                         const CutGeometry& geometry,
                                         const std::vector<detail::UnionPiece>& outline) {
    std::map<BodyId, const PieceUnion*> regions;
    // Duplicate keys take precedence over all per-region validation.
    for (const auto& region : geometry.unions)
        if (!regions.emplace(region.body, &region).second)
            return Error{"CUT_UNSUPPORTED",
                         body_name(mesh, region.body) + ": duplicate piece union"};
    for (const auto& [body, region] : regions) {
        const auto prefix = body_name(mesh, body) + ": ";
        auto ring = detail::normalize_ring(region->ring);
        if (!ring)
            return Error{"CUT_UNSUPPORTED",
                         prefix + (detail::zero_area_nonsimple(region->ring)
                                       ? "self-intersecting polygon"
                                       : "degenerate polygon")};
        auto topology = region->ring;
        topology.erase(std::unique(topology.begin(), topology.end()), topology.end());
        while (topology.size() > 1 && topology.front() == topology.back())
            topology.pop_back();
        if (detail::check_simple(topology) || detail::check_simple(ring.value()))
            return Error{"CUT_UNSUPPORTED", prefix + "self-intersecting polygon"};
        if (region->pieces.empty() || std::any_of(region->pieces.begin(),
                                                  region->pieces.end(),
                                                  [](const auto& piece) { return piece.empty(); }))
            return Error{"CUT_UNSUPPORTED", prefix + "degenerate polygon"};
        // At the I10 boundary, check public plane-body correspondence before
        // adapting it to the private zero-body representation.
        if (region->internal.size() != region->pieces.size())
            return Error{"cut/union", "invalid piece"};
        for (std::size_t k = 0; k < region->pieces.size(); ++k) {
            if (region->internal[k].size() != region->pieces[k].size())
                return Error{"cut/union", "invalid piece"};
            for (const auto& plane : region->pieces[k])
                if (plane.body != body)
                    return Error{"cut/union", "invalid piece"};
        }
    }
    std::set<BodyId> bodies;
    for (const auto& [name, body] : mesh.attr_table.bodies)
        bodies.insert(body);
    for (const auto& entry : mesh.attr_table.entries)
        bodies.insert(entry.body);
    for (const auto& plane : geometry.planes)
        if (plane.body != 0)
            bodies.insert(plane.body);
    BodyPieces prepared;
    const std::vector<detail::UnionPiece> identity(1);
    const auto& outer = outline.empty() ? identity : outline;
    for (auto body : bodies) {
        auto found = regions.find(body);
        std::vector<detail::UnionPiece> target;
        if (found == regions.end()) {
            target = identity;
        } else {
            const auto& region = *found->second;
            for (std::size_t l = 0; l < region.pieces.size(); ++l) {
                auto planes = normalized_planes(region.pieces[l]);
                if (!planes)
                    return planes.error();
                for (auto& plane : planes.value())
                    plane.body = 0;
                target.push_back({std::move(planes.value()), region.internal[l]});
            }
            if (auto canonical = canonical_convex_union(target))
                target = {std::move(*canonical)};
        }
        auto& combined = prepared[body];
        for (const auto& k : outer)
            for (const auto& l : target) {
                auto piece = k;
                piece.planes.insert(piece.planes.end(), l.planes.begin(), l.planes.end());
                piece.internal.insert(piece.internal.end(), l.internal.begin(), l.internal.end());
                combined.push_back(std::move(piece));
            }
    }
    return prepared;
}

bool caps_connected(const Polygon& a, V an, const Polygon& b, V bn, Real tau, Real length) {
    if (a.size() < 3 || b.size() < 3 || norm(add(an, bn)) > tau / length)
        return false;
    for (auto p : a)
        if (std::abs(dot(bn, sub(p, b[0]))) > tau)
            return false;
    for (auto p : b)
        if (std::abs(dot(an, sub(p, a[0]))) > tau)
            return false;
    int drop = 0;
    for (int d = 1; d < 3; ++d)
        if (std::abs(an[d]) > std::abs(an[drop]))
            drop = d;
    const int x = (drop + 1) % 3, y = (drop + 2) % 3;
    auto side = [&](V u, V v, V p) {
        return (v[x] - u[x]) * (p[y] - u[y]) - (v[y] - u[y]) * (p[x] - u[x]);
    };
    Real orientation = 0;
    for (std::size_t i = 1; i + 1 < a.size(); ++i)
        orientation += side(a[0], a[i], a[i + 1]);
    if (!(std::abs(orientation) > 0))
        return false;
    Polygon overlap = b;
    for (std::size_t i = 0; i < a.size() && !overlap.empty(); ++i) {
        Polygon next;
        for (std::size_t j = 0; j < overlap.size(); ++j) {
            V u = overlap[j], v = overlap[(j + 1) % overlap.size()];
            Real su = side(a[i], a[(i + 1) % a.size()], u);
            Real sv = side(a[i], a[(i + 1) % a.size()], v);
            if (orientation < 0) {
                su = -su;
                sv = -sv;
            }
            if (su >= 0)
                next.push_back(u);
            if ((su < 0 && sv > 0) || (su > 0 && sv < 0))
                next.push_back(add(u, mul(sub(v, u), su / (su - sv))));
        }
        overlap = std::move(next);
    }
    Polygon unique;
    for (auto p : overlap)
        if (std::none_of(unique.begin(), unique.end(), [&](V q) { return norm(sub(p, q)) <= tau; }))
            unique.push_back(p);
    Real area = 0;
    for (std::size_t i = 1; i + 1 < unique.size(); ++i)
        area += side(unique[0], unique[i], unique[i + 1]);
    return std::abs(area) / (2 * std::abs(an[drop])) > tau * tau;
}
bool connected_pieces(const std::vector<std::vector<Face>>& cells,
                      const std::vector<detail::UnionPiece>& pieces,
                      Real tau,
                      Real length) {
    if (cells.empty())
        return true;
    std::vector<bool> reached(cells.size());
    reached[0] = true;
    for (std::size_t pass = 0; pass < cells.size(); ++pass)
        for (std::size_t k = 0; k < cells.size(); ++k)
            for (std::size_t l = k + 1; l < cells.size(); ++l) {
                if (reached[k] == reached[l])
                    continue;
                bool connected = false;
                for (const auto& f : cells[k])
                    if (internal_face(f, pieces))
                        for (const auto& g : cells[l])
                            if (internal_face(g, pieces) &&
                                caps_connected(f.p, f.normal, g.p, g.normal, tau, length))
                                connected = true;
                if (connected)
                    reached[k] = reached[l] = true;
            }
    return std::all_of(reached.begin(), reached.end(), [](bool v) { return v; });
}
// Split boundary edges at existing vertices so separate coplanar fragments meet
// without T-junctions. Preserve the input face and vertex traversal order.
void split_edges(std::vector<std::vector<Index>>& rings, const Polygon& points, Real snap) {
    for (auto& ring : rings) {
        std::vector<Index> split;
        for (std::size_t j = 0; j < ring.size(); ++j) {
            Index a = ring[j], b = ring[(j + 1) % ring.size()];
            V edge = sub(points[b], points[a]);
            Real squared = dot(edge, edge);
            std::vector<std::pair<Real, Index>> along;
            for (std::size_t v = 0; v < points.size(); ++v) {
                if (static_cast<Index>(v) == a || static_cast<Index>(v) == b)
                    continue;
                Real t = dot(sub(points[v], points[a]), edge) / squared;
                if (t > 0 && t < 1 && norm(sub(points[v], add(points[a], mul(edge, t)))) <= snap)
                    along.emplace_back(t, static_cast<Index>(v));
            }
            std::sort(along.begin(), along.end());
            split.push_back(a);
            for (auto [t, v] : along)
                split.push_back(v);
        }
        ring = std::move(split);
    }
}
std::optional<Error> union_fault(std::string_view stage, bool enabled, bool pending) {
    if (enabled && pending)
        if (const char* requested = std::getenv("CHIPCAE_TEST_CUT_UNION_FAIL");
            requested && stage == requested)
            return Error{"cut/union/test",
                         "injected " + std::string(stage) + " after output and pending void"};
    return std::nullopt;
}
std::map<BodyId, Local> compact_embedded_attributes(const HexMeshArrays& m,
                                                    const std::vector<Local>& used_bodies) {
    Local next = 7;
    for (const auto& [name, list] : m.face_sets)
        if (!name.ends_with("|void"))
            for (auto a : list)
                next = std::max(next, a + 1);
    std::set<BodyId> used(used_bodies.begin(), used_bodies.end());
    std::map<BodyId, Local> out;
    for (const auto& [name, body] : m.attr_table.bodies)
        if (used.contains(body))
            out[body] = next++;
    return out;
}
void register_embedded(HexMeshArrays& m, const CutLayerArrays& c) {
    for (const auto& [ref, attrs] : c.face_sets) {
        auto& list = m.face_sets[ref];
        for (auto attr : attrs) {
            if (std::find(list.begin(), list.end(), attr) == list.end())
                list.push_back(attr);
            m.attr_table.boundary_names[attr] = ref;
        }
    }
}
std::optional<Error> validate_options(const CutOptions& o) {
    if (!(o.snap_phi >= 0) || !(o.small_sub_vf >= 0 && o.small_sub_vf < 1) ||
        (o.quad_degree != 2 && o.quad_degree != 4 && o.quad_degree != 6 && o.quad_degree != 8))
        return Error{"cut/options", "invalid thresholds"};
    return std::nullopt;
}
std::optional<Error> validate_source_lengths(const HexMeshArrays& mesh) {
    const auto length_error =
        [](const char* name, std::size_t actual, std::size_t expected, bool optional = false) {
            return Error{"cut",
                         std::string(name) + " length: actual=" + std::to_string(actual) +
                             ", expected=" + (optional ? "0 or " : "") + std::to_string(expected)};
        };
    const auto nodes = mesh.node_gid.size();
    if (mesh.vertices.size() % 3 != 0 || mesh.vertices.size() / 3 != nodes) {
        // Keep both the shape check and its diagnostic free of size overflow.
        const auto expected = nodes <= std::numeric_limits<std::size_t>::max() / 3
                                  ? std::to_string(3 * nodes)
                                  : "3 * " + std::to_string(nodes);
        return Error{"cut",
                     "vertices length: actual=" + std::to_string(mesh.vertices.size()) +
                         ", expected=" + expected};
    }
    if (mesh.elem_gid.size() != mesh.attribute.size())
        return length_error("elem_gid", mesh.elem_gid.size(), mesh.attribute.size());
    const auto elements = mesh.elem_gid.size();
    if (mesh.hex.size() % 8 != 0 || mesh.hex.size() / 8 != elements) {
        const auto expected = elements <= std::numeric_limits<std::size_t>::max() / 8
                                  ? std::to_string(8 * elements)
                                  : "8 * " + std::to_string(elements);
        return Error{"cut",
                     "hex length: actual=" + std::to_string(mesh.hex.size()) +
                         ", expected=" + expected};
    }
    if (mesh.partitioning.size() != 0 && mesh.partitioning.size() != mesh.elem_gid.size())
        return length_error("partitioning", mesh.partitioning.size(), mesh.elem_gid.size(), true);
    if (mesh.node_layer.size() != 0 && mesh.node_layer.size() != nodes)
        return length_error("node_layer", mesh.node_layer.size(), nodes, true);
    if (mesh.node_column.size() != 0 && mesh.node_column.size() != nodes)
        return length_error("node_column", mesh.node_column.size(), nodes, true);
    return std::nullopt;
}
// Bound batch growth while retaining amortized linear movement of the stored values.
template <class T>
void reserve_batch(std::vector<T>& values, std::size_t required) {
    if (required > values.capacity()) {
        const auto growth = std::min(values.capacity() / 4, values.max_size() - values.capacity());
        values.reserve(std::max(required, values.capacity() + growth));
    }
}
Expected<CutLayerArrays> generate(const HexMeshArrays& m,
                                  const CutGeometry& g,
                                  const CutOptions& o,
                                  const std::vector<detail::UnionPiece>* outline_pieces = nullptr,
                                  const std::vector<Real>* outline_phi = nullptr,
                                  bool union_call = false,
                                  const BodyPieces* body_pieces = nullptr) {
    // Generation reads coordinates, connectivity and GIDs before the finalization transaction.
    if (auto error = validate_source_lengths(m))
        return *error;
    if (auto error = validate_options(o))
        return *error;
    if (outline_phi && outline_phi->size() != m.vertices.size() / 3)
        return Error{"cut/union", "outline_phi size mismatch"};
    const auto* pieces = outline_pieces;
    CutLayerArrays c;
    if (o.export_polyhedra)
        c.polyhedra.emplace();
    // Match the preview writer's stable, one-based layer-name order.
    auto output_layers = m.attr_table.layers;
    if (o.export_polyhedra)
        for (const auto& attr : m.attr_table.entries)
            if (!output_layers.contains(attr.layer))
                output_layers[attr.layer] = static_cast<Local>(output_layers.size() + 1);
    std::vector<SimplexPoint> v_rule;
    std::vector<TriPoint> b_rule;
    if (o.quad_degree != 2) {
        auto volume_rule = tetra_rule(o.quad_degree);
        if (!volume_rule)
            return volume_rule.error();
        v_rule = std::move(volume_rule.value());
        auto boundary_rule = triangle_rule(o.quad_degree);
        if (!boundary_rule)
            return boundary_rule.error();
        b_rule = std::move(boundary_rule.value());
    }
    auto all_surface_rule = triangle_rule(o.quad_degree);
    if (!all_surface_rule)
        return all_surface_rule.error();
    std::vector<Plane> planes = g.planes;
    for (auto& p : planes) {
        Real length = norm(p.n);
        if (!(length > 0) || !std::isfinite(length) || !std::isfinite(p.d))
            return Error{"cut/plane", "nonfinite or zero normal"};
        p.n = mul(p.n, 1 / length);
        p.d /= length;
        if (pieces || body_pieces)
            continue;
        auto existing = std::find_if(c.level_sets.begin(), c.level_sets.end(), [&](const auto& v) {
            return v.body == p.body;
        });
        if (existing == c.level_sets.end()) {
            BodyLevelSet ls;
            ls.body = p.body;
            ls.phi.reserve(m.vertices.size() / 3);
            for (std::size_t i = 0; i < m.vertices.size(); i += 3)
                ls.phi.push_back(dot(p.n, {m.vertices[i], m.vertices[i + 1], m.vertices[i + 2]}) -
                                 p.d);
            c.level_sets.push_back(std::move(ls));
        } else
            for (std::size_t i = 0; i < existing->phi.size(); ++i)
                existing->phi[i] = std::max(
                    existing->phi[i],
                    dot(p.n, {m.vertices[3 * i], m.vertices[3 * i + 1], m.vertices[3 * i + 2]}) -
                        p.d);
    }
    std::vector<PieceBounds> bounds;
    std::map<BodyId, std::vector<PieceBounds>> body_bounds;
    if (body_pieces) {
        for (const auto& [body, list] : *body_pieces)
            for (const auto& piece : list)
                body_bounds[body].push_back(piece_bounds(piece, o.snap_phi));
        // Preserve the legacy field set, adding only bodies introduced by unions.
        std::set<BodyId> level_bodies;
        if (outline_phi) {
            for (const auto& [name, body] : m.attr_table.bodies)
                level_bodies.insert(body);
        } else {
            for (const auto& p : planes)
                level_bodies.insert(p.body);
        }
        for (const auto& region : g.unions)
            level_bodies.insert(region.body);
        for (const auto body : level_bodies) {
            BodyLevelSet ls{
                body,
                std::vector<Real>(m.vertices.size() / 3, -std::numeric_limits<Real>::infinity())};
            if (outline_phi)
                ls.phi = *outline_phi;
            const auto region = std::find_if(
                g.unions.begin(), g.unions.end(), [&](const auto& u) { return u.body == body; });
            for (std::size_t i = 0; i < ls.phi.size(); ++i) {
                for (const auto& p : planes)
                    if (p.body == 0 || p.body == body)
                        ls.phi[i] = std::max(
                            ls.phi[i],
                            dot(p.n,
                                {m.vertices[3 * i], m.vertices[3 * i + 1], m.vertices[3 * i + 2]}) -
                                p.d);
                if (region != g.unions.end())
                    ls.phi[i] =
                        std::max(ls.phi[i],
                                 detail::signed_distance(
                                     region->ring, {m.vertices[3 * i], m.vertices[3 * i + 1]}));
            }
            c.level_sets.push_back(std::move(ls));
        }
    } else if (pieces) {
        for (const auto& piece : *pieces)
            bounds.push_back(piece_bounds(piece, o.snap_phi));
        for (const auto& [name, body] : m.attr_table.bodies) {
            BodyLevelSet ls{body, *outline_phi};
            for (std::size_t i = 0; i < ls.phi.size(); ++i)
                for (const auto& p : planes)
                    if (p.body == 0 || p.body == body)
                        ls.phi[i] = std::max(
                            ls.phi[i],
                            dot(p.n,
                                {m.vertices[3 * i], m.vertices[3 * i + 1], m.vertices[3 * i + 2]}) -
                                p.d);
            c.level_sets.push_back(std::move(ls));
        }
    }
    constexpr int ids[6][4] = {
        {0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {3, 7, 6, 2}, {0, 4, 7, 3}, {1, 2, 6, 5}};
    const V normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
    for (std::size_t e = 0; e < m.attribute.size(); ++e) {
        std::array<V, 8> vertices;
        for (int j = 0; j < 8; ++j)
            for (int a = 0; a < 3; ++a)
                vertices[j][a] = m.vertices[3 * m.hex[8 * e + j] + a];
        V lo = vertices[0], size = sub(vertices[6], lo);
        Real jac = size[0] * size[1] * size[2];
        if (!(size[0] > 0 && size[1] > 0 && size[2] > 0))
            return Error{"cut/mesh", "positive affine box required"};
        auto body = m.attr_table.entries[static_cast<std::size_t>(m.attribute[e] - 1)].body;
        if (body_pieces)
            pieces = &body_pieces->at(body);
        const detail::UnionPiece* convex = nullptr;
        // I11 §2: one piece without internal faces keeps the legacy convex path bitwise.
        // Multiple pieces or any internal face must use clip_piece.
        if (body_pieces && pieces->size() == 1 &&
            std::none_of(pieces->front().internal.begin(),
                         pieces->front().internal.end(),
                         [](bool internal) { return internal; })) {
            convex = &pieces->front();
            pieces = nullptr;
        }
        if (!pieces) {
            // Stop at the first changing plane: later planes must see the clipped
            // vertices, so mixed cells restart the original clipping sequence.
            enum class Classification { Inside, Outside, Mixed };
            const auto classify = [&](const Plane& p) {
                bool negative = false, positive = false;
                for (const auto& v : vertices) {
                    const Real f = dot(p.n, v) - p.d;
                    const Real phi = std::abs(f) <= o.snap_phi ? Real(0) : f;
                    negative |= phi < 0;
                    positive |= phi > 0;
                }
                return !positive  ? Classification::Inside
                       : negative ? Classification::Mixed
                                  : Classification::Outside;
            };
            auto state = Classification::Inside;
            if (convex)
                for (const auto& p : convex->planes) {
                    state = classify(p);
                    if (state != Classification::Inside)
                        break;
                }
            if (state == Classification::Inside)
                for (const auto& p : planes)
                    if (p.body == 0 || p.body == body) {
                        state = classify(p);
                        if (state != Classification::Inside)
                            break;
                    }
            if (state == Classification::Outside)
                c.void_elem.push_back(static_cast<Local>(e));
            if (state != Classification::Mixed)
                continue;
        }
        std::vector<Face> faces;
        for (int f = 0; f < 6; ++f) {
            Polygon p;
            for (int j : ids[f])
                p.push_back(vertices[j]);
            faces.push_back({p, normals[f], false});
        }
        const auto& cell_bounds = body_pieces ? body_bounds.at(body) : bounds;
        const Real length = std::max({size[0], size[1], size[2]});
        const Real physical_snap =
            std::max(o.snap_phi, 32 * std::numeric_limits<Real>::epsilon() * length);
        std::vector<std::vector<Face>> cells;
        if (pieces) {
            for (std::size_t k = 0; k < pieces->size(); ++k) {
                if (cell_bounds[k].hi[0] <= lo[0] || cell_bounds[k].lo[0] >= lo[0] + size[0] ||
                    cell_bounds[k].hi[1] <= lo[1] || cell_bounds[k].lo[1] >= lo[1] + size[1])
                    continue;
                auto result =
                    clip_piece(faces, (*pieces)[k], k, planes, body, o.snap_phi, physical_snap);
                if (!result)
                    return result.error();
                auto clipped = std::move(result.value());
                if (union_fault("self_touching_face",
                                union_call,
                                !c.vq_w.empty() && !c.void_elem.empty()) &&
                    !clipped.empty() && clipped.front().p.size() >= 4) {
                    // Exercise real snap cleanup after output and pending voids.
                    // A B C A D keeps the positive-area A B C lobe.
                    auto& ring = clipped.front().p;
                    ring.insert(ring.end() - 1, ring.front());
                    auto cleaned = clean_faces(std::move(clipped), physical_snap);
                    if (!cleaned)
                        return cleaned.error();
                    clipped = std::move(cleaned.value());
                }
                if (convex_volume(clipped) > 0)
                    cells.push_back(std::move(clipped));
            }
            if (!connected_pieces(cells, *pieces, physical_snap, length))
                return Error{"outline.unsupported", "outline: disconnected solid in one cell"};
            faces.clear();
            for (const auto& cell : cells)
                for (const auto& f : cell)
                    if (!internal_face(f, *pieces))
                        faces.push_back(f);
        } else {
            if (convex)
                for (const auto& p : convex->planes)
                    faces = clip(std::move(faces), p.n, p.d, o.snap_phi);
            for (const auto& p : planes)
                if (p.body == 0 || p.body == body)
                    faces = clip(std::move(faces), p.n, p.d, o.snap_phi);
            if (!faces.empty())
                cells.push_back(faces);
        }
        if (cells.empty()) {
            c.void_elem.push_back(static_cast<Local>(e));
            continue;
        }
        bool embedded = false;
        for (const auto& f : faces)
            embedded |= f.embedded;
        if (!embedded)
            continue;
        V center = face_center(cells.front());
        c.cut_elem.push_back(static_cast<Local>(e));
        c.cut_elem_gid.push_back(m.elem_gid[e]);
        c.sub_attribute.push_back(m.attribute[e]);
        auto xi = [&](V p) {
            for (int a = 0; a < 3; ++a)
                p[a] = (p[a] - lo[a]) / size[a];
            return p;
        };
        Real volume = 0;
        V exterior{};
        for (const auto& cell : cells) {
            const V piece_center = face_center(cell);
            Real piece_volume = 0;
            for (const auto& f : cell)
                for (std::size_t j = 1; j + 1 < f.p.size(); ++j) {
                    V a = f.p[0], b = f.p[j], d = f.p[j + 1];
                    Real area = norm(cross(sub(b, a), sub(d, a))) / 2;
                    Real vol = std::abs(dot(sub(a, piece_center),
                                            cross(sub(b, piece_center), sub(d, piece_center)))) /
                               6;
                    if (pieces)
                        piece_volume += vol;
                    else
                        volume += vol;
                    std::array<V, 4> tet{piece_center, a, b, d};
                    if (o.quad_degree == 2) {
                        constexpr Real high = .58541019662496845446, low = .13819660112501051518;
                        for (int q = 0; q < 4; ++q) {
                            V point{};
                            for (int k = 0; k < 4; ++k)
                                point = add(point, mul(tet[k], q == k ? high : low));
                            point = xi(point);
                            for (int k = 0; k < 3; ++k)
                                c.vq_xi[k].push_back(point[k]);
                            c.vq_w.push_back(vol / (4 * jac));
                        }
                    } else
                        for (const auto& q : v_rule) {
                            V point{};
                            for (int k = 0; k < 4; ++k)
                                point = add(point, mul(tet[k], q.l[k]));
                            point = xi(point);
                            for (int k = 0; k < 3; ++k)
                                c.vq_xi[k].push_back(point[k]);
                            c.vq_w.push_back(vol * q.w * 6 / jac);
                        }
                    if (pieces && internal_face(f, *pieces))
                        continue;
                    // Mesh owns quadrature on every cut face, including the
                    // surviving pieces of the original Cartesian boundary faces.
                    int side = -1;
                    if (!f.embedded) {
                        for (int k = 0; k < 3; ++k)
                            if (std::abs(f.normal[k]) > .5)
                                side = 2 * k + (f.normal[k] > 0 ? 1 : 0);
                    }
                    for (const auto& q : all_surface_rule.value()) {
                        V point{};
                        for (int k = 0; k < 3; ++k)
                            point = add(point, mul(std::array<V, 3>{a, b, d}[k], q.l[k]));
                        point = xi(point);
                        for (int k = 0; k < 3; ++k)
                            c.sq_xi[k].push_back(point[k]);
                        c.sq_w.push_back(area * q.w * 2);
                        c.sq_side.push_back(side);
                    }
                    if (f.embedded) {
                        for (auto vertex : {a, b, d}) {
                            auto reference = xi(vertex);
                            c.eb_points.insert(c.eb_points.end(), vertex.begin(), vertex.end());
                            c.eb_xi.insert(c.eb_xi.end(), reference.begin(), reference.end());
                            c.eb_normals.insert(
                                c.eb_normals.end(), f.normal.begin(), f.normal.end());
                            c.eb_parent_elem.push_back(static_cast<Local>(e));
                        }
                        if (o.quad_degree == 2)
                            for (int q = 0; q < 3; ++q) {
                                V point = xi(add(mul(add(a, add(b, d)), Real(1) / 6),
                                                 mul(q == 0   ? a
                                                     : q == 1 ? b
                                                              : d,
                                                     Real(1) / 2)));
                                for (int k = 0; k < 3; ++k) {
                                    c.bq_xi[k].push_back(point[k]);
                                    c.bq_n[k].push_back(f.normal[k]);
                                }
                                c.bq_w.push_back(area / 3);
                                c.bq_bdr_attr.push_back(body);
                            }
                        else
                            for (const auto& q : b_rule) {
                                V point{};
                                for (int k = 0; k < 3; ++k)
                                    point = add(point, mul(std::array<V, 3>{a, b, d}[k], q.l[k]));
                                point = xi(point);
                                for (int k = 0; k < 3; ++k) {
                                    c.bq_xi[k].push_back(point[k]);
                                    c.bq_n[k].push_back(f.normal[k]);
                                }
                                c.bq_w.push_back(area * q.w * 2);
                                c.bq_bdr_attr.push_back(body);
                            }
                    } else
                        exterior = add(exterior, mul(f.normal, area));
                }
            if (pieces)
                volume += piece_volume;
        }
        if (auto fault =
                union_fault("clipping", union_call, !c.vq_w.empty() && !c.void_elem.empty()))
            return *fault;
        if (c.polyhedra) {
            // Physical snap, independent of the normalized signed-distance test.
            Real snap = std::max(o.snap_phi,
                                 32 * std::numeric_limits<Real>::epsilon() *
                                     std::max({size[0], size[1], size[2]}));
            std::vector<V> points;
            std::vector<std::vector<Index>> rings;
            for (const auto& f : faces) {
                std::vector<Index> ring;
                for (auto p : f.p) {
                    auto it = std::find_if(
                        points.begin(), points.end(), [&](V q) { return norm(sub(p, q)) <= snap; });
                    Index id = it - points.begin();
                    if (it == points.end())
                        points.push_back(p);
                    if (std::find(ring.begin(), ring.end(), id) == ring.end())
                        ring.push_back(id);
                }
                V area{};
                for (std::size_t j = 1; j + 1 < ring.size(); ++j)
                    area = add(area,
                               cross(sub(points[ring[j]], points[ring[0]]),
                                     sub(points[ring[j + 1]], points[ring[0]])));
                if (ring.size() >= 3 &&
                    (pieces ? norm(area) / 2 > snap * snap : norm(area) / 2 >= snap * snap))
                    rings.push_back(std::move(ring));
            }
            if (pieces)
                split_edges(rings, points, snap);
            Real signed_volume = 0;
            for (const auto& ring : rings)
                for (std::size_t j = 1; j + 1 < ring.size(); ++j)
                    signed_volume +=
                        dot(sub(points[ring[0]], center),
                            cross(sub(points[ring[j]], center), sub(points[ring[j + 1]], center))) /
                        6;
            std::map<std::pair<Index, Index>, int> edges;
            for (const auto& ring : rings)
                for (std::size_t j = 0; j < ring.size(); ++j)
                    ++edges[{ring[j], ring[(j + 1) % ring.size()]}];
            bool closed = true;
            for (const auto& [edge, count] : edges) {
                auto reverse = edges.find({edge.second, edge.first});
                closed &= count == 1 && reverse != edges.end() && reverse->second == 1;
            }
            if (!(rings.size() >= 4 && signed_volume > 0 && closed)) {
                std::ostringstream reason;
                reason << std::setprecision(std::numeric_limits<Real>::max_digits10)
                       << "elem_gid=" << m.elem_gid[e] << " rings=" << rings.size()
                       << " signed_volume=" << signed_volume << " closed=" << std::boolalpha
                       << closed;
                return Error{"cut/polyhedron", reason.str()};
            }
            {
                auto& out = *c.polyhedra;
                std::vector<Index> remap(points.size(), -1);
                for (const auto& ring : rings) {
                    for (auto id : ring) {
                        if (remap[id] < 0) {
                            remap[id] = out.points.size() / 3;
                            auto ref = xi(points[id]);
                            out.points.insert(
                                out.points.end(), points[id].begin(), points[id].end());
                            out.point_xi.insert(out.point_xi.end(), ref.begin(), ref.end());
                            out.point_parent_elem.push_back(static_cast<Local>(e));
                        }
                        out.face_conn.push_back(remap[id]);
                    }
                    out.poly_faces.push_back(out.face_off.size() - 1);
                    out.face_off.push_back(out.face_conn.size());
                }
                out.poly_off.push_back(out.poly_faces.size());
                const auto& attr = m.attr_table.entries[m.attribute[e] - 1];
                out.layer_id.push_back(output_layers.at(attr.layer));
                out.material_id.push_back(attr.material);
                out.body.push_back(body);
                out.cell_kind.push_back(1);
                out.parent_elem_gid.push_back(m.elem_gid[e]);
                out.volume.push_back(signed_volume);
                out.volfrac_ref.push_back(volume / jac);
            }
        }
        if (auto fault = union_fault("export", union_call, !c.vq_w.empty() && !c.void_elem.empty()))
            return *fault;
        c.sub_volfrac.push_back(volume / jac);
        if (c.sub_attribute.size() > static_cast<std::size_t>(std::numeric_limits<Local>::max()) ||
            c.sq_w.size() > static_cast<std::size_t>(std::numeric_limits<Local>::max()) ||
            c.vq_w.size() > static_cast<std::size_t>(std::numeric_limits<Local>::max()) ||
            c.bq_w.size() > static_cast<std::size_t>(std::numeric_limits<Local>::max()))
            return Error{"cut/capacity", "quadrature CSR exceeds signed 32-bit capacity"};
        if (volume / jac < o.small_sub_vf)
            c.small_subs.push_back(static_cast<Local>(c.sub_attribute.size() - 1));
        c.sub_off.push_back(static_cast<Local>(c.sub_attribute.size()));
        c.sq_off.push_back(static_cast<Local>(c.sq_w.size()));
        c.vq_off.push_back(static_cast<Local>(c.vq_w.size()));
        c.bq_off.push_back(static_cast<Local>(c.bq_w.size()));
        c.exterior_area_vector.push_back(exterior);
    }
    auto eb = compact_embedded_attributes(m, c.bq_bdr_attr);
    for (auto& a : c.bq_bdr_attr)
        a = eb.at(a);
    for (const auto& [name, body] : m.attr_table.bodies)
        if (eb.contains(body))
            c.face_sets[canonical_interface("body:" + name, "void")] = {eb[body]};
    return c;
}
// Read retained cells in output order without copying connectivity or node data.
// Node indices remain in the immutable input until commit.
struct RetainedMesh {
    const HexMeshArrays& source;
    const HexMeshArrays& metadata;
    std::span<const std::size_t> elements;

    Local node(std::size_t e, int corner) const { return source.hex[8 * elements[e] + corner]; }
    Index gid(std::size_t e) const { return source.elem_gid[elements[e]]; }
    Local partition(std::size_t e) const { return source.partitioning[elements[e]]; }
};
void rebuild_faces(const RetainedMesh& retained, HexMeshArrays& m, CutLayerArrays& c) {
    const auto& mesh = retained.source;
    // Rebuild exposed quadrilaterals; trimmed exterior pieces remain in cut quadrature.
    const auto original_key = [&](std::size_t source) {
        std::array<Local, 4> key;
        std::copy_n(mesh.bdr_quad.begin() + 4 * source, 4, key.begin());
        std::sort(key.begin(), key.end());
        return key;
    };
    // Retain a permutation of the immutable input boundary. Its sorted keys are
    // computed once (input boundary size only) so the sort comparator does not
    // re-sort two keys per comparison; they are released before the face scan.
    std::vector<std::size_t> original_boundary(mesh.bdr_attribute.size());
    std::iota(original_boundary.begin(), original_boundary.end(), std::size_t{0});
    {
        std::vector<std::array<Local, 4>> keys(original_boundary.size());
        for (std::size_t i = 0; i < keys.size(); ++i)
            keys[i] = original_key(i);
        // Descending source breaks ties with the old map's last assignment first.
        std::sort(
            original_boundary.begin(), original_boundary.end(), [&](std::size_t a, std::size_t b) {
                return keys[a] != keys[b] ? keys[a] < keys[b] : a > b;
            });
    }
    m.bdr_quad.clear();
    m.bdr_attribute.clear();
    constexpr int fi[6][4] = {
        {0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {3, 7, 6, 2}, {0, 4, 7, 3}, {1, 2, 6, 5}};
    struct FaceRecord {
        std::array<Local, 4> key;
        Local elem, face;
    };
    // A face belongs to the bucket of its smallest vertex. Several faces of a
    // cell share that vertex, so store the cell only once per distinct minimum.
    // This needs at most four Local references per hex instead of six size_t
    // face occurrences. Full keys exist only while visiting one vertex bucket.
    const auto minimum_vertex = [&](std::size_t e, Local f) {
        Local v = retained.node(e, fi[f][0]);
        for (int j = 1; j < 4; ++j)
            v = std::min(v, retained.node(e, fi[f][j]));
        return static_cast<std::size_t>(v);
    };
    const auto visit_minima = [&](std::size_t e, auto visit) {
        std::array<std::size_t, 6> minima;
        for (Local f = 0; f < 6; ++f)
            minima[f] = minimum_vertex(e, f);
        std::sort(minima.begin(), minima.end());
        const auto end = std::unique(minima.begin(), minima.end());
        for (auto it = minima.begin(); it != end; ++it)
            visit(*it);
    };
    std::vector<std::size_t> offsets(mesh.vertices.size() / 3 + 1);
    for (std::size_t e = 0; e < m.attribute.size(); ++e)
        visit_minima(e, [&](auto v) { ++offsets[v]; });
    // Inclusive sums and decrementing insertion leave bucket starts in offsets.
    std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
    std::vector<Local> cells(offsets.back());
    for (std::size_t e = 0; e < m.attribute.size(); ++e)
        visit_minima(e, [&](auto v) { cells[--offsets[v]] = static_cast<Local>(e); });
    // A group retains the first source and its full count, including nonmanifold
    // duplicates. Reconstruct orientation from connectivity, never the sorted key.
    const auto quad = [&](Local elem, Local face) {
        std::array<Local, 4> v;
        for (int j = 0; j < 4; ++j)
            v[j] = retained.node(elem, fi[face][j]);
        return v;
    };
    const auto visit_groups = [&](auto visit) {
        std::vector<FaceRecord> boundary;
        for (std::size_t v = 0; v + 1 < offsets.size(); ++v) {
            boundary.clear();
            for (auto i = offsets[v]; i < offsets[v + 1]; ++i) {
                const auto e = cells[i];
                for (Local f = 0; f < 6; ++f) {
                    if (minimum_vertex(e, f) != v)
                        continue;
                    FaceRecord record{{}, e, f};
                    record.key = quad(record.elem, record.face);
                    std::sort(record.key.begin(), record.key.end());
                    boundary.push_back(record);
                }
            }
            std::sort(boundary.begin(), boundary.end(), [](const auto& a, const auto& b) {
                for (std::size_t i = 0; i < a.key.size(); ++i)
                    if (a.key[i] != b.key[i])
                        return a.key[i] < b.key[i];
                return std::tie(a.elem, a.face) < std::tie(b.elem, b.face);
            });
            // Ascending buckets and local key order together give the original
            // global map order, even with permuted nodes or nonmanifold faces.
            for (std::size_t begin = 0; begin < boundary.size();) {
                auto end = begin + 1;
                while (end < boundary.size() && boundary[end].key == boundary[begin].key)
                    ++end;
                visit(boundary, begin, end);
                begin = end;
            }
        }
    };
    auto quad_area = [&](const std::array<Local, 4>& q) {
        Real area = 1;
        std::array<Real, 3> span{};
        for (int d = 0; d < 3; ++d) {
            Real lo = mesh.vertices[3 * q[0] + d], hi = lo;
            for (auto v : q) {
                lo = std::min(lo, mesh.vertices[3 * v + d]);
                hi = std::max(hi, mesh.vertices[3 * v + d]);
            }
            span[d] = hi - lo;
        }
        for (auto v : span)
            if (v > 0)
                area *= v;
        return area;
    };
    auto body_name = [&](BodyId id) {
        for (const auto& [name, body] : m.attr_table.bodies)
            if (body == id)
                return name;
        return std::string{};
    };
    Local next_attr = 1;
    for (auto a : m.bdr_attribute)
        next_attr = std::max(next_attr, a + 1);
    for (const auto& [name, list] : m.face_sets)
        for (auto a : list)
            next_attr = std::max(next_attr, a + 1);
    std::map<BodyId, Local> exposed_attr;
    // Keep only source orientation and attribute during the scan. Materialize
    // quadrilaterals after releasing the buckets, exposed first then aligned.
    struct BoundaryFace {
        Local elem, face, attribute;
    };
    std::vector<BoundaryFace> exposed, aligned;
    auto original = original_boundary.begin();
    auto input_key =
        original != original_boundary.end() ? original_key(*original) : std::array<Local, 4>{};
    const auto visit_boundary = [&](const auto& boundary, std::size_t begin, std::size_t end) {
        const auto& rec = boundary[begin];
        const auto& key = rec.key;
        // Both sequences have the same key order. A merge avoids a tree lookup
        // for every interior face, while retaining the original attribute map's
        // last-write rule for duplicate input boundary keys.
        while (original != original_boundary.end() && input_key < key) {
            ++original;
            if (original != original_boundary.end())
                input_key = original_key(*original);
        }
        const bool was_boundary = original != original_boundary.end() && input_key == key;
        if (end - begin == 1) {
            const auto v = quad(rec.elem, rec.face);
            if (was_boundary) {
                reserve_batch(exposed, exposed.size() + 1);
                exposed.push_back({rec.elem, rec.face, mesh.bdr_attribute[*original]});
                return;
            }
            auto elem = rec.elem;
            auto body = m.attr_table.entries[m.attribute[elem] - 1].body;
            auto name = canonical_interface("body:" + body_name(body), "void");
            auto [it, inserted] = exposed_attr.emplace(body, next_attr);
            if (inserted) {
                ++next_attr;
                m.face_sets[name].push_back(it->second);
                m.attr_table.boundary_names[it->second] = name;
                HexMeshArrays::InterfaceReport report;
                report.name = name;
                fill_interface_sides(report, m);
                m.preparation_report.push_back(report);
            }
            reserve_batch(exposed, exposed.size() + 1);
            exposed.push_back({rec.elem, rec.face, it->second});
            for (auto& r : m.preparation_report)
                if (r.name == name) {
                    ++r.aligned_faces;
                    r.aligned_area += quad_area(v);
                }
        } else if (end - begin == 2 && was_boundary)
            aligned.push_back({rec.elem, rec.face, mesh.bdr_attribute[*original]});
    };

    // Reuse these groups for finalize's single activation mask. The public cache
    // also stores a complete mesh and a second face map, neither needed here.
    std::vector<char> active(m.attr_table.entries.size() + 1);
    for (std::size_t a = 1; a <= m.attr_table.entries.size(); ++a)
        if (static_cast<Local>(a) != c.void_attribute)
            active[a] = 1;
    std::vector<Index> ids;
    ids.reserve(m.attribute.size());
    for (std::size_t e = 0; e < m.attribute.size(); ++e) {
        if (m.attribute[e] <= 0)
            continue;
        const auto a = static_cast<std::size_t>(m.attribute[e]);
        if (a < active.size() && active[a])
            ids.push_back(retained.gid(e));
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    const std::set<Index> cut(c.cut_elem_gid.begin(), c.cut_elem_gid.end());
    std::vector<bool> activated(m.attribute.size()), cut_cell(m.attribute.size());
    for (std::size_t e = 0; e < m.attribute.size(); ++e) {
        activated[e] = std::binary_search(ids.begin(), ids.end(), retained.gid(e));
        cut_cell[e] = cut.contains(retained.gid(e));
    }
    std::vector<Index>().swap(ids);
    // fi lists bottom, top, ymin, ymax, xmin, xmax; the cache traverses
    // MFEM faces as bottom, ymin, xmax, ymax, xmin, top.
    constexpr Local mfem_face[6] = {0, 5, 1, 3, 4, 2};
    struct Neighbor {
        Local a, b, fa, fb, encounter_elem, encounter_face;
    };
    std::vector<Neighbor> pairs;
    visit_groups([&](const auto& boundary, std::size_t begin, std::size_t end) {
        visit_boundary(boundary, begin, end);
        // The cache's map retains the minimum (element, MFEM face) occurrence
        // of each key and pairs every later occurrence with it. The boundary
        // comparator uses fi order, so find that cache occurrence explicitly.
        auto first = begin;
        for (auto i = begin + 1; i < end; ++i)
            if (std::pair{boundary[i].elem, mfem_face[boundary[i].face]} <
                std::pair{boundary[first].elem, mfem_face[boundary[first].face]})
                first = i;
        for (auto i = begin; i < end; ++i) {
            if (i == first)
                continue;
            auto a = boundary[first].elem, b = boundary[i].elem;
            if (!(cut_cell[a] || cut_cell[b]) || !activated[a] || !activated[b])
                continue;
            auto fa = mfem_face[boundary[first].face], fb = mfem_face[boundary[i].face];
            const auto encounter_elem = b, encounter_face = fb;
            if (retained.gid(a) > retained.gid(b)) {
                std::swap(a, b);
                std::swap(fa, fb);
            }
            pairs.push_back({a, b, fa, fb, encounter_elem, encounter_face});
        }
    });
    // The scan has consumed the buckets and input-boundary permutation. Release
    // them before appending the aligned patches can grow the boundary arrays.
    std::vector<std::size_t>().swap(offsets);
    std::vector<Local>().swap(cells);
    std::vector<std::size_t>().swap(original_boundary);
    // Aligned internal patches follow all exposed faces, in the same key order.
    m.bdr_quad.reserve(4 * (exposed.size() + aligned.size()));
    m.bdr_attribute.reserve(exposed.size() + aligned.size());
    for (const auto& rec : exposed) {
        const auto v = quad(rec.elem, rec.face);
        m.bdr_quad.insert(m.bdr_quad.end(), v.begin(), v.end());
        m.bdr_attribute.push_back(rec.attribute);
    }
    for (const auto& rec : aligned) {
        const auto v = quad(rec.elem, rec.face);
        m.bdr_quad.insert(m.bdr_quad.end(), v.begin(), v.end());
        m.bdr_attribute.push_back(rec.attribute);
    }
    // The cache emits a neighbor when its second face is encountered in MFEM
    // traversal order. Each occurrence has a unique (element, MFEM face), so
    // sorting the later occurrences reproduces that traversal exactly, even
    // for nonmanifold groups. GID orientation never changes the saved encounter.
    std::sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) {
        return std::tie(a.encounter_elem, a.encounter_face) <
               std::tie(b.encounter_elem, b.encounter_face);
    });
    for (const auto& p : pairs) {
        c.gp_elem_gid[0].push_back(retained.gid(p.a));
        c.gp_elem_gid[1].push_back(retained.gid(p.b));
        c.gp_face.push_back(-1);
        c.gp_face_gid.push_back(retained.gid(p.a) * 6 + p.fa);
        c.gp_face_minus.push_back(p.fa);
        c.gp_face_plus.push_back(p.fb);
        c.gp_owner_rank.push_back(retained.partition(p.a));
    }
}
// Preparation owns metadata and maps; commit reuses the input's cell/node buffers.
struct PreparedCut {
    HexMeshArrays mesh;
    CutLayerArrays cut;
    std::vector<Local> element_map, node_map;
    // These offsets address the original buffers, rather than compacted Local indices.
    std::vector<std::size_t> element_sources;
    std::size_t kept_nodes = 0;
};
void fill_partial_shared_faces(const RetainedMesh& retained, CutLayerArrays& cut) {
    const auto& mesh = retained.source;
    for (auto& gids : cut.psf_elem_gid)
        gids.clear();
    cut.psf_side.clear();
    cut.psf_area.clear();
    cut.psf_centroid.clear();
    if (cut.cut_elem.empty())
        return;

    struct Cell {
        V lo{}, hi{}, h{};
    };
    const auto cell_bounds = [&](std::size_t e) {
        Cell cell;
        cell.lo.fill(std::numeric_limits<Real>::infinity());
        cell.hi.fill(-std::numeric_limits<Real>::infinity());
        for (int j = 0; j < 8; ++j) {
            const auto v = retained.node(e, j);
            for (int d = 0; d < 3; ++d) {
                cell.lo[d] = std::min(cell.lo[d], mesh.vertices[3 * v + d]);
                cell.hi[d] = std::max(cell.hi[d], mesh.vertices[3 * v + d]);
            }
        }
        for (int d = 0; d < 3; ++d)
            cell.h[d] = cell.hi[d] - cell.lo[d];
        return cell;
    };
    std::vector<Cell> cells;
    cells.reserve(cut.cut_elem.size());
    // A side's quadrature describes its entire opening, so pair only opposite
    // faces whose plane and both full tangential intervals coincide. Coordinates
    // come directly from shared Cartesian bounds, independent of axis metadata.
    using FaceExtent = std::array<Real, 5>;
    const auto face_extent = [](const Cell& cell, Local side) -> FaceExtent {
        const auto axis = side / 2, t1 = (axis + 1) % 3, t2 = (axis + 2) % 3;
        return {side % 2 ? cell.hi[axis] : cell.lo[axis],
                cell.lo[t1],
                cell.hi[t1],
                cell.lo[t2],
                cell.hi[t2]};
    };
    struct Neighbor {
        std::size_t elem = 0, count = 0;
        Real full = 0;
    };
    struct RequestedFace {
        std::size_t row;
        Local side;
    };
    // Across a maximum cut face the neighbor's lower corner is known; across
    // a minimum face its upper corner is known. Two corner lookups per retained
    // cell replace six plane/extent searches. Full extents still decide matches.
    std::array<std::map<V, std::vector<RequestedFace>>, 2> requested_corners;
    std::vector<std::array<Neighbor, 6>> neighbors(cut.cut_elem.size());
    // Finalization has validated these local indices. Tensor-grid cells have
    // conforming Cartesian faces; a shared extent must identify one neighbor.
    std::vector<bool> is_cut(retained.elements.size()), is_void(retained.elements.size());
    for (auto e : cut.cut_elem)
        is_cut[e] = true;
    for (auto e : cut.void_elem)
        is_void[e] = true;
    for (std::size_t r = 0; r < cut.cut_elem.size(); ++r) {
        const auto& cell = cells.emplace_back(cell_bounds(cut.cut_elem[r]));
        for (Local side = 0; side < 6; ++side) {
            auto corner = side % 2 ? cell.lo : cell.hi;
            corner[side / 2] = side % 2 ? cell.hi[side / 2] : cell.lo[side / 2];
            requested_corners[side % 2][corner].push_back({r, side});
        }
    }
    for (std::size_t e = 0; e < retained.elements.size(); ++e) {
        if (is_cut[e] || is_void[e] || retained.metadata.attribute[e] == cut.void_attribute)
            continue;
        const auto cell = cell_bounds(e);
        for (Local parity = 0; parity < 2; ++parity) {
            const auto& corners = requested_corners[parity];
            const auto found = corners.find(parity ? cell.lo : cell.hi);
            if (found == corners.end())
                continue;
            for (const auto& request : found->second) {
                const auto side = request.side, axis = side / 2;
                if (face_extent(cell, side ^ 1) != face_extent(cells[request.row], side))
                    continue;
                auto& neighbor = neighbors[request.row][side];
                neighbor.elem = e;
                ++neighbor.count;
                neighbor.full = cell.h[(axis + 1) % 3] * cell.h[(axis + 2) % 3];
            }
        }
    }
    struct Record {
        Index cut_gid, neighbor_gid;
        Local side;
        Real area;
        V centroid;
    };
    std::vector<Record> records;
    for (std::size_t r = 0; r < cut.cut_elem.size(); ++r) {
        const auto e = cut.cut_elem[r];
        const auto& cell = cells[r];
        std::array<long double, 6> area{};
        std::array<std::array<long double, 3>, 6> moment{};
        // Scan once, preserving each side's original quadrature order and the
        // Real multiplication used by FVM before accumulating in long double.
        for (auto q = cut.sq_off[r]; q < cut.sq_off[r + 1]; ++q) {
            const auto side = cut.sq_side[q];
            const auto w = cut.sq_w[q];
            if (side < 0 || w == 0)
                continue;
            area[side] += w;
            for (int d = 0; d < 3; ++d) {
                const Real offset = cell.h[d] * cut.sq_xi[d][q];
                moment[side][d] += static_cast<long double>(w) * offset;
            }
        }
        for (Local side = 0; side < 6; ++side) {
            if (area[side] == 0)
                continue;
            const auto& neighbor = neighbors[r][side];
            // Count all occurrences of an extent; overlapping duplicate cells
            // do not define a unique neighbor for the one-record-per-side contract.
            if (neighbor.count != 1)
                continue;
            const auto n = neighbor.elem;
            const Real full = neighbor.full;
            const Real opening = static_cast<Real>(area[side]);
            if (!(std::abs(full - opening) > 1e-12 * std::max(full, opening)))
                continue;
            Record record{retained.gid(e), retained.gid(n), side, opening, {}};
            for (int d = 0; d < 3; ++d)
                record.centroid[d] = cell.lo[d] + static_cast<Real>(moment[side][d] / area[side]);
            records.push_back(record);
        }
    }
    std::sort(records.begin(), records.end(), [](const Record& a, const Record& b) {
        return std::tie(a.cut_gid, a.side) < std::tie(b.cut_gid, b.side);
    });
    for (const auto& record : records) {
        cut.psf_elem_gid[0].push_back(record.cut_gid);
        cut.psf_elem_gid[1].push_back(record.neighbor_gid);
        cut.psf_side.push_back(record.side);
        cut.psf_area.push_back(record.area);
        cut.psf_centroid.push_back(record.centroid);
    }
}
Expected<PreparedCut> prepare_finalize(const HexMeshArrays& mesh,
                                       const CutOptions& o,
                                       Expected<CutLayerArrays> result,
                                       bool union_call = false) {
    if (auto error = validate_source_lengths(mesh))
        return *error;
    if (!result)
        return result.error();
    PreparedCut prepared;
    prepared.cut = std::move(result.value());
    auto& c = prepared.cut;
    // Emission is complete. Discard quadrature growth slack before allocating
    // the face buckets. Copies still belong to the private transaction.
    for (auto& xi : c.vq_xi)
        xi.shrink_to_fit();
    c.vq_w.shrink_to_fit();
    for (auto& xi : c.bq_xi)
        xi.shrink_to_fit();
    for (auto& n : c.bq_n)
        n.shrink_to_fit();
    c.bq_w.shrink_to_fit();
    c.bq_bdr_attr.shrink_to_fit();
    for (auto& xi : c.sq_xi)
        xi.shrink_to_fit();
    c.sq_w.shrink_to_fit();
    c.sq_side.shrink_to_fit();
    c.eb_points.shrink_to_fit();
    c.eb_xi.shrink_to_fit();
    c.eb_normals.shrink_to_fit();
    c.eb_parent_elem.shrink_to_fit();
    const bool pending_void = !c.void_elem.empty() && !c.vq_w.empty();
    auto& m = prepared.mesh;
    m.attr_table = mesh.attr_table;
    m.face_sets = mesh.face_sets;
    m.preparation_report = mesh.preparation_report;
    register_embedded(m, c);
    std::set<Local> empty(c.void_elem.begin(), c.void_elem.end());
    auto& map = prepared.element_map;
    map.assign(mesh.attribute.size(), -1);
    const auto kept = mesh.attribute.size() - (o.keep_void ? 0 : empty.size());
    prepared.element_sources.reserve(kept);
    m.attribute.reserve(kept);
    m.pending_cut.reserve(mesh.pending_cut.size());
    if (o.keep_void && !empty.empty()) {
        c.void_attribute = static_cast<Local>(m.attr_table.entries.size() + 1);
        m.attr_table.entries.push_back({"void", "", 0, 0});
    }
    for (std::size_t e = 0; e < mesh.attribute.size(); ++e)
        if (o.keep_void || !empty.contains(static_cast<Local>(e))) {
            map[e] = static_cast<Local>(m.attribute.size());
            prepared.element_sources.push_back(e);
            m.attribute.push_back(empty.contains(static_cast<Local>(e)) ? c.void_attribute
                                                                        : mesh.attribute[e]);
        }
    if (c.polyhedra)
        for (auto& e : c.polyhedra->point_parent_elem)
            e = map[e];
    for (auto& e : c.cut_elem)
        e = map[e];
    for (auto& e : c.eb_parent_elem)
        e = map[e];
    if (o.keep_void) {
        for (auto& e : c.void_elem)
            e = map[e];
    } else
        c.void_elem.clear();
    for (auto e : mesh.pending_cut)
        if (map[e] >= 0)
            m.pending_cut.push_back(map[e]);
    // All output indices are remapped. Source order alone suffices for commit.
    std::vector<Local>().swap(map);
    std::vector<Local> attrmap(m.attr_table.entries.size() + 1);
    std::vector<AttributeRecord> records;
    std::vector<char> used(attrmap.size());
    for (auto a : m.attribute) {
        if (a <= 0)
            continue;
        const auto index = static_cast<std::size_t>(a);
        if (index < used.size())
            used[index] = 1;
    }
    for (std::size_t a = 1; a < attrmap.size(); ++a)
        if (used[a]) {
            records.push_back(m.attr_table.entries[a - 1]);
            attrmap[a] = static_cast<Local>(records.size());
        }
    for (auto& a : m.attribute)
        a = attrmap[a];
    for (auto& a : c.sub_attribute)
        a = attrmap[a];
    if (c.void_attribute >= 1)
        c.void_attribute = attrmap[c.void_attribute];
    for (auto& [ref, list] : m.attr_table.references) {
        std::vector<Local> kept;
        for (auto a : list)
            if (attrmap[a])
                kept.push_back(attrmap[a]);
        list = std::move(kept);
    }
    m.attr_table.entries = std::move(records);
    const RetainedMesh retained{mesh, m, prepared.element_sources};
    rebuild_faces(retained, m, c);
    // Plan stable node compaction without duplicating coordinates or metadata.
    auto& remap = prepared.node_map;
    remap.assign(mesh.node_gid.size(), -1);
    for (std::size_t e = 0; e < retained.elements.size(); ++e)
        for (int j = 0; j < 8; ++j)
            remap[retained.node(e, j)] = 0;
    for (std::size_t v = 0; v < remap.size(); ++v)
        if (remap[v] == 0)
            remap[v] = static_cast<Local>(prepared.kept_nodes++);
    for (auto& v : m.bdr_quad)
        v = remap[v];
    for (auto& ls : c.level_sets) {
        for (std::size_t v = 0; v < remap.size(); ++v)
            if (remap[v] >= 0)
                ls.phi[remap[v]] = ls.phi[v];
        ls.phi.resize(prepared.kept_nodes);
    }
    m.attr_frame.assign(9 * m.attr_table.entries.size(), 0);
    for (std::size_t a = 0; a < m.attr_table.entries.size(); ++a)
        for (int d = 0; d < 3; ++d)
            m.attr_frame[9 * a + 4 * d] = 1;
    for (const auto& [name, list] : c.face_sets) {
        HexMeshArrays::InterfaceReport* report = nullptr;
        for (auto& r : m.preparation_report)
            if (r.name == name)
                report = &r;
        if (!report) {
            HexMeshArrays::InterfaceReport added;
            added.name = name;
            m.preparation_report.push_back(added);
            fill_interface_sides(m.preparation_report.back(), m);
            report = &m.preparation_report.back();
        }
        for (std::size_t q = 0; q < c.bq_w.size(); ++q)
            if (std::find(list.begin(), list.end(), c.bq_bdr_attr[q]) != list.end())
                report->cut_area += c.bq_w[q];
        for (std::size_t sub = 0; sub < c.sub_attribute.size(); ++sub)
            if (c.bq_off[sub + 1] > c.bq_off[sub] &&
                std::find(list.begin(), list.end(), c.bq_bdr_attr[c.bq_off[sub]]) != list.end())
                ++report->cut_faces;
    }
    if (union_call) {
        if (c.sub_off.size() != c.cut_elem.size() + 1 ||
            c.cut_elem_gid.size() != c.cut_elem.size() ||
            c.exterior_area_vector.size() != c.cut_elem.size() ||
            c.sub_attribute.size() != c.cut_elem.size() ||
            c.sub_volfrac.size() != c.cut_elem.size() || c.vq_off.size() != c.cut_elem.size() + 1 ||
            c.bq_off.size() != c.cut_elem.size() + 1 || c.sq_off.size() != c.cut_elem.size() + 1 ||
            static_cast<std::size_t>(c.vq_off.back()) != c.vq_w.size() ||
            static_cast<std::size_t>(c.bq_off.back()) != c.bq_w.size() ||
            static_cast<std::size_t>(c.sq_off.back()) != c.sq_w.size())
            return Error{"cut/union", "invalid remapped quadrature"};
        for (const auto& ls : c.level_sets)
            if (ls.phi.size() != prepared.kept_nodes)
                return Error{"cut/union", "invalid remapped level set"};
        for (std::size_t row = 0; row < c.cut_elem.size(); ++row) {
            auto e = c.cut_elem[row];
            if (e < 0 || static_cast<std::size_t>(e) >= m.attribute.size() ||
                c.cut_elem_gid[row] != retained.gid(e))
                return Error{"cut/union", "invalid remapped element"};
        }
        for (auto sub : c.small_subs)
            if (sub < 0 || static_cast<std::size_t>(sub) >= c.sub_attribute.size())
                return Error{"cut/union", "invalid remapped small subcell"};
        if (auto fault = union_fault("final_validation", true, pending_void))
            return *fault;
    }
    fill_partial_shared_faces(retained, c);
    return prepared;
}
CutLayerArrays commit_finalize(HexMeshArrays& mesh, PreparedCut&& prepared) {
    const bool has_partitioning = !mesh.partitioning.empty();
    const bool has_node_layer = !mesh.node_layer.empty();
    const bool has_node_column = !mesh.node_column.empty();
    auto& m = prepared.mesh;
    // Every destination is at or below its source. All allocating work and error
    // returns have finished; only scalar moves, shrinking and swaps remain.
    for (std::size_t target = 0; target < prepared.element_sources.size(); ++target) {
        const auto e = prepared.element_sources[target];
        for (int j = 0; j < 8; ++j)
            mesh.hex[8 * target + j] = prepared.node_map[mesh.hex[8 * e + j]];
        mesh.elem_gid[target] = mesh.elem_gid[e];
        if (has_partitioning)
            mesh.partitioning[target] = mesh.partitioning[e];
    }
    mesh.hex.resize(8 * m.attribute.size());
    mesh.elem_gid.resize(m.attribute.size());
    if (has_partitioning)
        mesh.partitioning.resize(m.attribute.size());
    for (std::size_t v = 0; v < prepared.node_map.size(); ++v)
        if (const auto target = prepared.node_map[v]; target >= 0) {
            const auto offset = static_cast<std::size_t>(target);
            for (int d = 0; d < 3; ++d)
                mesh.vertices[3 * offset + d] = mesh.vertices[3 * v + d];
            mesh.node_gid[target] = mesh.node_gid[v];
            if (has_node_layer)
                mesh.node_layer[target] = mesh.node_layer[v];
            if (has_node_column)
                mesh.node_column[target] = mesh.node_column[v];
        }
    mesh.vertices.resize(3 * prepared.kept_nodes);
    mesh.node_gid.resize(prepared.kept_nodes);
    if (has_node_layer)
        mesh.node_layer.resize(prepared.kept_nodes);
    if (has_node_column)
        mesh.node_column.resize(prepared.kept_nodes);
    mesh.attribute.swap(m.attribute);
    mesh.pending_cut.swap(m.pending_cut);
    mesh.bdr_quad.swap(m.bdr_quad);
    mesh.bdr_attribute.swap(m.bdr_attribute);
    mesh.attr_frame.swap(m.attr_frame);
    std::swap(mesh.attr_table, m.attr_table);
    mesh.face_sets.swap(m.face_sets);
    mesh.preparation_report.swap(m.preparation_report);
    return std::move(prepared.cut);
}
Expected<CutLayerArrays> finalize(HexMeshArrays& mesh,
                                  const CutOptions& o,
                                  Expected<CutLayerArrays> result,
                                  bool union_call = false) {
    auto prepared = prepare_finalize(mesh, o, std::move(result), union_call);
    if (!prepared)
        return prepared.error();
    return commit_finalize(mesh, std::move(prepared.value()));
}
} // namespace
// The four-argument outline overload shares this file's private cut transaction.
Expected<std::optional<CutLayerArrays>> apply_outline_cut(HexMeshArrays& mesh,
                                                          const Footprint& outline,
                                                          const CutOptions& options,
                                                          const CutGeometry& extra) {
    auto ring = outline.polygon;
    if (ring.empty() && extra.planes.empty() && extra.unions.empty())
        return std::optional<CutLayerArrays>{};
    CutGeometry geometry;
    if (!ring.empty()) {
        for (auto v : ring) {
            const auto& box = outline.box;
            if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || v[0] < box[0] || v[0] > box[2] ||
                v[1] < box[1] || v[1] > box[3])
                return Error{"outline", "outline polygon vertex outside outline.box"};
        }
        if (ring.size() > 1 && ring.front() == ring.back())
            ring.pop_back();
        double area = 0;
        for (std::size_t i = 0; i < ring.size(); ++i) {
            auto a = ring[i], b = ring[(i + 1) % ring.size()];
            area += a[0] * b[1] - a[1] * b[0];
        }
        if (ring.size() < 3 || !std::isfinite(area) || area == 0)
            return Error{"outline.unsupported", "outline must be a convex polygon"};
        // Canonical winding and start keep plane arithmetic and array order identical.
        if (area < 0)
            std::reverse(ring.begin(), ring.end());
        auto first = std::min_element(ring.begin(), ring.end(), [](auto a, auto b) {
            return a[1] < b[1] || (a[1] == b[1] && a[0] < b[0]);
        });
        std::rotate(ring.begin(), first, ring.end());
        for (std::size_t i = 0; i < ring.size(); ++i) {
            auto a = ring[i], b = ring[(i + 1) % ring.size()];
            double nx = b[1] - a[1], ny = a[0] - b[0];
            const double length = std::hypot(nx, ny);
            if (length == 0)
                return Error{"outline.unsupported", "duplicate outline vertex"};
            nx /= length;
            ny /= length;
            const double d = nx * a[0] + ny * a[1];
            for (auto v : ring)
                if (nx * v[0] + ny * v[1] - d > 1e-12)
                    return Error{"outline.unsupported", "non-convex outlines are not supported"};
            for (const auto& [name, body] : mesh.attr_table.bodies)
                geometry.planes.push_back({body, {nx, ny, 0}, d});
        }
    }
    geometry.planes.insert(geometry.planes.end(), extra.planes.begin(), extra.planes.end());
    geometry.unions = extra.unions;
    auto opt = options;
    opt.export_polyhedra = true;
    opt.keep_void = false;
    auto generated = [&]() -> Expected<CutLayerArrays> {
        if (geometry.unions.empty())
            return generate(mesh, geometry, opt);
        if (auto error = validate_options(opt))
            return *error;
        auto pieces = prepare_body_pieces(mesh, geometry, {});
        if (!pieces)
            return pieces.error();
        return generate(mesh, geometry, opt, nullptr, nullptr, true, &pieces.value());
    }();
    auto clipped = prepare_finalize(mesh, opt, std::move(generated), !geometry.unions.empty());
    if (!clipped) {
        if (!extra.unions.empty())
            return clipped.error();
        return Error{"outline", clipped.error().path + ": " + clipped.error().reason};
    }
    if (clipped.value().mesh.attribute.empty())
        return Error{"outline", "empty cut domain"};
    return std::optional<CutLayerArrays>{commit_finalize(mesh, std::move(clipped.value()))};
}
Expected<CutLayerArrays>
build_cut_layer(const HexMeshArrays& m, const CutGeometry& g, const CutOptions& o) {
    if (g.unions.empty())
        return generate(m, g, o);
    if (auto error = validate_options(o))
        return *error;
    auto prepared = prepare_body_pieces(m, g, {});
    if (!prepared)
        return prepared.error();
    return generate(m, g, o, nullptr, nullptr, true, &prepared.value());
}
Expected<CutLayerArrays>
build_cut_layer(HexMeshArrays& mesh, const CutGeometry& g, const CutOptions& o) {
    if (g.unions.empty())
        return finalize(mesh, o, generate(mesh, g, o));
    if (auto error = validate_options(o))
        return *error;
    auto prepared = prepare_body_pieces(mesh, g, {});
    if (!prepared)
        return prepared.error();
    return finalize(mesh, o, generate(mesh, g, o, nullptr, nullptr, true, &prepared.value()), true);
}
} // namespace chipcae::mesh::cut

namespace chipcae::mesh::cut::detail {
namespace {
Expected<PreparedCut> prepare_cut_layer_union(const HexMeshArrays& mesh,
                                              const std::vector<UnionPiece>& pieces,
                                              const CutGeometry& extra,
                                              const CutOptions& options,
                                              const std::vector<Real>& outline_phi) {
    if (pieces.empty())
        return Error{"cut/union", "invalid piece"};
    for (const auto& piece : pieces) {
        if (piece.internal.size() != piece.planes.size())
            return Error{"cut/union", "invalid piece"};
        for (const auto& plane : piece.planes)
            if (plane.body != 0)
                return Error{"cut/union", "invalid piece"};
    }
    if (outline_phi.size() != mesh.vertices.size() / 3)
        return Error{"cut/union", "outline_phi size mismatch"};
    const bool fast = extra.unions.empty() && pieces.size() == 1 &&
                      std::none_of(pieces[0].internal.begin(),
                                   pieces[0].internal.end(),
                                   [](bool v) { return v; });
    CutGeometry geometry = extra;
    std::vector<UnionPiece> normalized = pieces;
    if (fast) {
        geometry.planes.clear();
        for (const auto& plane : pieces[0].planes)
            for (const auto& [name, body] : mesh.attr_table.bodies)
                geometry.planes.push_back({body, plane.n, plane.d});
        geometry.planes.insert(geometry.planes.end(), extra.planes.begin(), extra.planes.end());
    } else {
        for (auto& piece : normalized) {
            auto planes = normalized_planes(piece.planes);
            if (!planes)
                return planes.error();
            piece.planes = std::move(planes.value());
        }
    }
    std::optional<BodyPieces> prepared;
    if (!extra.unions.empty()) {
        auto bodies = prepare_body_pieces(mesh, extra, normalized);
        if (!bodies)
            return bodies.error();
        prepared = std::move(bodies.value());
    }
    // Same generator and transactional finalizer as the mutable legacy entry;
    // union-only cleanup is disabled for the bitwise single-piece fast path.
    return prepare_finalize(mesh,
                            options,
                            generate(mesh,
                                     geometry,
                                     options,
                                     fast ? nullptr : &normalized,
                                     fast ? nullptr : &outline_phi,
                                     true,
                                     prepared ? &*prepared : nullptr),
                            true);
}
} // namespace
Expected<CutLayerArrays> build_cut_layer_union(HexMeshArrays& mesh,
                                               const std::vector<UnionPiece>& pieces,
                                               const CutGeometry& extra,
                                               const CutOptions& options,
                                               const std::vector<Real>& outline_phi) {
    auto prepared = prepare_cut_layer_union(mesh, pieces, extra, options, outline_phi);
    if (!prepared)
        return prepared.error();
    return commit_finalize(mesh, std::move(prepared.value()));
}
// Implementation-only outline entry: the public detail builder also permits an
// empty result. Outline must reject it before the shared transaction commits.
Expected<std::optional<CutLayerArrays>>
apply_outline_cut_union(HexMeshArrays& mesh,
                        const std::vector<UnionPiece>& pieces,
                        const CutGeometry& extra,
                        const CutOptions& options,
                        const std::vector<Real>& outline_phi) {
    auto prepared = prepare_cut_layer_union(mesh, pieces, extra, options, outline_phi);
    if (!prepared) {
        if (!extra.unions.empty() || prepared.error().path == "outline.unsupported")
            return prepared.error();
        return Error{"outline", prepared.error().path + ": " + prepared.error().reason};
    }
    if (prepared.value().mesh.attribute.empty())
        return Error{"outline", "empty cut domain"};
    return std::optional<CutLayerArrays>{commit_finalize(mesh, std::move(prepared.value()))};
}

// Implementation-local probes delegate to the same predicates used above.
Expected<bool> union_caps_connected_for_test(
    const Polygon& a, const V& an, const Polygon& b, const V& bn, Real tau, Real length) {
    return caps_connected(a, an, b, bn, tau, length);
}
Expected<std::vector<Source>> union_face_sources_for_test(const HexMeshArrays& mesh,
                                                          Local elem,
                                                          const UnionPiece& piece,
                                                          std::size_t k,
                                                          const CutGeometry& extra,
                                                          const CutOptions& options) {
    constexpr int ids[6][4] = {
        {0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {3, 7, 6, 2}, {0, 4, 7, 3}, {1, 2, 6, 5}};
    const V normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
    std::array<V, 8> vertices;
    for (int j = 0; j < 8; ++j)
        for (int a = 0; a < 3; ++a)
            vertices[j][a] = mesh.vertices[3 * mesh.hex[8 * elem + j] + a];
    std::vector<Face> faces;
    for (int f = 0; f < 6; ++f) {
        Polygon p;
        for (int j : ids[f])
            p.push_back(vertices[j]);
        faces.push_back({p, normals[f], false});
    }
    auto normalized = normalized_planes(piece.planes);
    if (!normalized)
        return normalized.error();
    auto ep = normalized_planes(extra.planes);
    if (!ep)
        return ep.error();
    auto size = sub(vertices[6], vertices[0]);
    Real snap =
        std::max(options.snap_phi,
                 32 * std::numeric_limits<Real>::epsilon() * std::max({size[0], size[1], size[2]}));
    auto body = mesh.attr_table.entries[mesh.attribute[elem] - 1].body;
    auto clipped = clip_piece(std::move(faces),
                              UnionPiece{normalized.value(), piece.internal},
                              k,
                              ep.value(),
                              body,
                              options.snap_phi,
                              snap);
    if (!clipped)
        return clipped.error();
    std::vector<Source> sources;
    for (const auto& f : clipped.value())
        sources.push_back(f.source);
    return sources;
}
} // namespace chipcae::mesh::cut::detail
