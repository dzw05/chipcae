#include "vem_prism_k2.hpp"

#include "vem_k2_algebra.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace chipcae::fem::detail {
namespace {
using chipcae::mesh::Error;
using namespace k2;
constexpr double kGeometryTolerance = 256.0 * std::numeric_limits<double>::epsilon();
constexpr double kReproductionTolerance = 2e-9;
// Four-point Gauss on [0,1]; Duffy products integrate all required P4 moments.
constexpr std::array<double, 4> kGaussX{
    0.0694318442029737124, 0.330009478207571868, 0.669990521792428132, 0.930568155797026288};
constexpr std::array<double, 4> kGaussW{
    0.173927422568726929, 0.326072577431273071, 0.326072577431273071, 0.173927422568726929};
constexpr std::array<std::size_t, 8> kPerimeter{0, 2, 8, 6, 1, 5, 7, 3};
constexpr std::array<std::array<unsigned, 3>, 10> kPowers{{{0, 0, 0},
                                                           {1, 0, 0},
                                                           {0, 1, 0},
                                                           {0, 0, 1},
                                                           {2, 0, 0},
                                                           {1, 1, 0},
                                                           {1, 0, 1},
                                                           {0, 2, 0},
                                                           {0, 1, 1},
                                                           {0, 0, 2}}};

auto monomials(const K2Point& p) {
    return std::array<double, 10>{1,
                                  p[0],
                                  p[1],
                                  p[2],
                                  p[0] * p[0],
                                  p[0] * p[1],
                                  p[0] * p[2],
                                  p[1] * p[1],
                                  p[1] * p[2],
                                  p[2] * p[2]};
}
K2Point normalized(const K2Point& p, const K2Point& center, double scale) {
    return scaled(add(p, center, -1.0), 1.0 / scale);
}
std::array<double, 3> lagrange(double s) {
    return {2.0 * (s - 0.5) * (s - 1.0), 4.0 * s * (1.0 - s), 2.0 * s * (s - 0.5)};
}
struct QuadPoint {
    K2Point point;
    double jacobian;
};
QuadPoint quad_point(const std::array<K2Point, 4>& c, double s, double t) {
    const auto low = add(scaled(c[0], 1.0 - s), c[1], s);
    const auto high = add(scaled(c[3], 1.0 - s), c[2], s);
    const auto ds = add(scaled(add(c[1], c[0], -1), 1.0 - t), add(c[2], c[3], -1), t);
    const auto dt = add(high, low, -1);
    return {add(scaled(low, 1.0 - t), high, t), norm(cross(ds, dt))};
}
K2Point polygon_area_vector(const std::vector<K2Point>& corners) {
    K2Point area{};
    for (std::size_t i = 1; i + 1 < corners.size(); ++i) {
        area =
            add(area, cross(add(corners[i], corners[0], -1), add(corners[i + 1], corners[0], -1)));
    }
    return area;
}
Expected<std::vector<K2QuadraturePoint>> polygon_quadrature(const std::vector<K2Point>& corners) {
    const auto area = polygon_area_vector(corners);
    const double measure = norm(area);
    if (!std::isfinite(measure) || !(measure > 0)) {
        return Error{"vem/k2/geometry", "degenerate polygon integration plane"};
    }
    const auto normal = scaled(area, 1 / measure);
    double length = 0;
    for (const auto& p : corners) {
        length = std::max(length, norm(add(p, corners[0], -1)));
    }
    const double tolerance = kGeometryTolerance * length * length;
    std::vector<std::size_t> ring(corners.size());
    std::iota(ring.begin(), ring.end(), 0);
    std::vector<std::array<std::size_t, 3>> triangles;
    // Positive ear triangles integrate only inside a simple nonconvex face.
    // They are quadrature geometry, not finite elements or additional dofs.
    while (ring.size() > 3) {
        bool clipped = false;
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const auto a = ring[(i + ring.size() - 1) % ring.size()];
            const auto b = ring[i], c = ring[(i + 1) % ring.size()];
            const auto ab = add(corners[b], corners[a], -1);
            const auto bc = add(corners[c], corners[b], -1);
            const double turn = dot(cross(ab, bc), normal);
            if (std::abs(turn) <= tolerance && dot(ab, bc) > 0) {
                ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(i));
                clipped = true;
                break;
            }
            if (!(turn > tolerance)) {
                continue;
            }
            bool contains = false;
            for (auto v : ring) {
                if (v == a || v == b || v == c) {
                    continue;
                }
                const auto& p = corners[v];
                if (dot(cross(ab, add(p, corners[a], -1)), normal) >= -tolerance &&
                    dot(cross(bc, add(p, corners[b], -1)), normal) >= -tolerance &&
                    dot(cross(add(corners[a], corners[c], -1), add(p, corners[c], -1)), normal) >=
                        -tolerance) {
                    contains = true;
                    break;
                }
            }
            if (!contains) {
                triangles.push_back({a, b, c});
                ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(i));
                clipped = true;
                break;
            }
        }
        if (!clipped) {
            return Error{"vem/k2/geometry", "polygon ear triangulation failed"};
        }
    }
    triangles.push_back({ring[0], ring[1], ring[2]});
    std::vector<K2QuadraturePoint> result;
    for (const auto& triangle : triangles) {
        const auto origin = corners[triangle[0]];
        const auto a = add(corners[triangle[1]], origin, -1);
        const auto b = add(corners[triangle[2]], origin, -1);
        const double jacobian = norm(cross(a, b));
        if (!(jacobian > tolerance)) {
            continue;
        }
        for (std::size_t i = 0; i < kGaussX.size(); ++i) {
            for (std::size_t j = 0; j < kGaussX.size(); ++j) {
                const double u = kGaussX[i], v = (1 - u) * kGaussX[j];
                result.push_back(
                    {add(add(origin, a, u), b, v), jacobian * (1 - u) * kGaussW[i] * kGaussW[j]});
            }
        }
    }
    return result;
}
// Enhanced polygon face: H1 projector with its constant fixed by the mean.
// For k=2 the enhancement fixes every remaining P2 moment to this projector.
// This is the equivalent-projector construction of Ahmad et al. (2013),
// instantiated from Green's identity, not a fit to vertex samples.
Expected<K2Matrix> polygon_face_values(const K2Face& face) {
    const std::size_t n = face.corners.size(), count = 2 * n + 1;
    const auto origin = face.corners[0];
    const auto edge = add(face.corners[1], origin, -1);
    const auto axis0 = scaled(edge, 1.0 / norm(edge));
    const auto axis1 = cross(face.normal, axis0);
    double length = 0;
    for (const auto& p : face.corners) {
        length = std::max(length, norm(add(p, origin, -1)));
    }
    const auto coordinate = [&](const K2Point& p) {
        const auto delta = scaled(add(p, origin, -1), 1.0 / length);
        return std::array<double, 2>{dot(delta, axis0), dot(delta, axis1)};
    };
    const auto basis = [](const std::array<double, 2>& p) {
        return std::array<double, 6>{1, p[0], p[1], p[0] * p[0], p[0] * p[1], p[1] * p[1]};
    };
    const auto derivatives = [&](const std::array<double, 2>& p) {
        return std::array<std::array<double, 6>, 2>{
            {{0, 1 / length, 0, 2 * p[0] / length, p[1] / length, 0},
             {0, 0, 1 / length, 0, p[0] / length, 2 * p[1] / length}}};
    };
    K2Matrix gram(6, 6), rhs(6, count);
    std::array<double, 6> means{};
    for (const auto& q : face.quadrature) {
        const auto m = basis(coordinate(q.point));
        const auto dm = derivatives(coordinate(q.point));
        for (std::size_t i = 0; i < 6; ++i) {
            means[i] += q.weight * m[i];
            for (std::size_t j = 0; j < 6; ++j) {
                gram(i, j) += q.weight * (dm[0][i] * dm[0][j] + dm[1][i] * dm[1][j]);
            }
        }
    }
    for (std::size_t e = 0; e < n; ++e) {
        const auto direction = add(face.corners[(e + 1) % n], face.corners[e], -1);
        const double edge_length = norm(direction);
        const auto outward = scaled(cross(direction, face.normal), 1 / edge_length);
        const double nx = dot(outward, axis0), ny = dot(outward, axis1);
        for (std::size_t g = 0; g < kGaussX.size(); ++g) {
            const auto p = add(face.corners[e], direction, kGaussX[g]);
            const auto dm = derivatives(coordinate(p));
            const auto shape = lagrange(kGaussX[g]);
            const std::array<std::size_t, 3> ids{e, n + e, (e + 1) % n};
            for (std::size_t i = 1; i < 6; ++i) {
                for (std::size_t a = 0; a < 3; ++a) {
                    rhs(i, ids[a]) +=
                        edge_length * kGaussW[g] * shape[a] * (nx * dm[0][i] + ny * dm[1][i]);
                }
            }
        }
    }
    rhs(3, count - 1) -= 2 * face.area / (length * length);
    rhs(5, count - 1) -= 2 * face.area / (length * length);
    for (std::size_t j = 0; j < 6; ++j) {
        gram(0, j) = means[j];
    }
    rhs(0, count - 1) = face.area;
    auto projection = solve(gram, rhs);
    if (!projection) {
        return Error{"vem/k2/face-projector", "singular enhanced polygon face projector"};
    }
    K2Matrix values(face.quadrature.size(), count);
    for (std::size_t g = 0; g < face.quadrature.size(); ++g) {
        const auto m = basis(coordinate(face.quadrature[g].point));
        for (std::size_t a = 0; a < count; ++a) {
            for (std::size_t i = 0; i < 6; ++i) {
                values(g, a) += m[i] * (*projection)(i, a);
            }
        }
    }
    return values;
}
Expected<K2Face> make_face(std::vector<K2Point> corners, std::vector<std::size_t> ids) {
    K2Face face;
    face.corners = std::move(corners);
    face.dofs = std::move(ids);
    const auto area = polygon_area_vector(face.corners);
    const double measure = norm(area);
    if (!std::isfinite(measure) || !(measure > 0)) {
        return Error{"vem/k2/geometry", "degenerate prism face"};
    }
    face.normal = scaled(area, 1 / measure);
    bool convex_quad = face.corners.size() == 4;
    for (std::size_t i = 0; convex_quad && i < 4; ++i) {
        const auto a = add(face.corners[(i + 1) % 4], face.corners[i], -1);
        const auto b = add(face.corners[(i + 2) % 4], face.corners[(i + 1) % 4], -1);
        convex_quad = dot(cross(a, b), face.normal) > kGeometryTolerance * measure;
    }
    if (convex_quad) {
        const std::array<K2Point, 4> quad{
            face.corners[0], face.corners[1], face.corners[2], face.corners[3]};
        auto map = q2_moment_trace(quad);
        if (!map) {
            return map.error();
        }
        face.area = map.value().area;
        face.integration_values = K2Matrix(16, 9);
        std::size_t g = 0;
        for (std::size_t j = 0; j < kGaussX.size(); ++j) {
            for (std::size_t i = 0; i < kGaussX.size(); ++i, ++g) {
                const auto q = quad_point(quad, kGaussX[i], kGaussX[j]);
                face.quadrature.push_back({q.point, q.jacobian * kGaussW[i] * kGaussW[j]});
                const auto s = lagrange(kGaussX[i]), t = lagrange(kGaussX[j]);
                for (std::size_t a = 0; a < 9; ++a) {
                    for (std::size_t node = 0; node < 9; ++node) {
                        face.integration_values(g, a) +=
                            s[node % 3] * t[node / 3] * map.value().moments_to_nodal(node, a);
                    }
                }
            }
        }
    } else {
        auto quadrature = polygon_quadrature(face.corners);
        if (!quadrature) {
            return quadrature.error();
        }
        face.quadrature = std::move(quadrature.value());
        for (const auto& q : face.quadrature) {
            face.area += q.weight;
        }
        auto values = polygon_face_values(face);
        if (!values) {
            return values.error();
        }
        face.integration_values = std::move(values.value());
    }
    return face;
}
bool valid_condensation(const PrismK2Element& e) {
    return e.boundary_dofs > 0 && valid(e.cell_from_boundary) && valid(e.inverse_cell) &&
           e.cell_from_boundary.rows == 3 && e.cell_from_boundary.cols == 3 * e.boundary_dofs &&
           e.inverse_cell.rows == 3 && e.inverse_cell.cols == 3;
}
bool reproduction(const K2Matrix& projection, const K2Matrix& dofs) {
    const auto product = multiply(projection, dofs);
    for (std::size_t i = 0; i < product.rows; ++i) {
        for (std::size_t j = 0; j < product.cols; ++j) {
            if (!std::isfinite(product(i, j)) ||
                std::abs(product(i, j) - (i == j ? 1.0 : 0.0)) > kReproductionTolerance) {
                return false;
            }
        }
    }
    return true;
}
} // namespace

Expected<Q2MomentTrace> q2_moment_trace(const std::array<K2Point, 4>& corners) {
    for (const auto& p : corners) {
        if (!finite(p)) {
            return Error{"vem/k2/trace", "nonfinite quadrilateral corner"};
        }
    }
    const auto e0 = add(corners[1], corners[0], -1);
    auto normal = cross(e0, add(corners[2], corners[1], -1));
    double scale = 0;
    for (const auto& p : corners) {
        scale = std::max(scale, norm(add(p, corners[0], -1)));
    }
    if (!std::isfinite(scale) || !(scale > 0) ||
        !(norm(normal) > kGeometryTolerance * scale * scale)) {
        return Error{"vem/k2/trace", "degenerate quadrilateral"};
    }
    normal = scaled(normal, 1 / norm(normal));
    for (std::size_t i = 0; i < 4; ++i) {
        if (std::abs(dot(add(corners[i], corners[0], -1), normal)) > kGeometryTolerance * scale ||
            !(dot(cross(add(corners[(i + 1) % 4], corners[i], -1),
                        add(corners[(i + 2) % 4], corners[(i + 1) % 4], -1)),
                  normal) > kGeometryTolerance * scale * scale)) {
            return Error{"vem/k2/trace", "quadrilateral must be planar and strictly convex"};
        }
    }
    Q2MomentTrace result;
    result.nodal_to_moments = K2Matrix(9, 9);
    for (std::size_t a = 0; a < 8; ++a) {
        result.nodal_to_moments(a, kPerimeter[a]) = 1;
    }
    for (std::size_t j = 0; j < 3; ++j) {
        for (std::size_t i = 0; i < 3; ++i) {
            result.nodes[i + 3 * j] = quad_point(corners, 0.5 * i, 0.5 * j).point;
        }
    }
    for (std::size_t i = 0; i < kGaussX.size(); ++i) {
        for (std::size_t j = 0; j < kGaussX.size(); ++j) {
            const auto q = quad_point(corners, kGaussX[i], kGaussX[j]);
            const double weight = kGaussW[i] * kGaussW[j] * q.jacobian;
            result.area += weight;
            const auto s = lagrange(kGaussX[i]), t = lagrange(kGaussX[j]);
            for (std::size_t a = 0; a < 9; ++a) {
                result.nodal_to_moments(8, a) += weight * s[a % 3] * t[a / 3];
            }
        }
    }
    if (!std::isfinite(result.area) || !(result.area > 0)) {
        return Error{"vem/k2/trace", "nonfinite or zero face area"};
    }
    for (std::size_t a = 0; a < 9; ++a) {
        result.nodal_to_moments(8, a) /= result.area;
    }
    auto inverse = solve(result.nodal_to_moments, identity(9));
    if (!inverse) {
        return Error{"vem/k2/trace", "singular Q2 mean conversion"};
    }
    result.moments_to_nodal = std::move(*inverse);
    return result;
}

Expected<PrismK2Element> prism_element_k2(const PrismK2Input& cell) {
    if (!std::isfinite(cell.young) || !(cell.young > 0) || !std::isfinite(cell.poisson) ||
        !(cell.poisson > -1 && cell.poisson < 0.5)) {
        return Error{"vem/k2/material", "require finite E>0 and -1<nu<0.5"};
    }
    const std::size_t n = cell.vertices.size();
    if (n < 3 || !std::isfinite(cell.z0) || !std::isfinite(cell.z1) || !(cell.z1 > cell.z0)) {
        return Error{"vem/k2/geometry", "require a polygon and finite z1>z0"};
    }
    K2Point low{cell.vertices[0][0], cell.vertices[0][1], cell.z0};
    K2Point high{low[0], low[1], cell.z1};
    for (const auto& p : cell.vertices) {
        if (!finite(p)) {
            return Error{"vem/k2/geometry", "nonfinite footprint vertex"};
        }
        for (std::size_t d = 0; d < 2; ++d) {
            low[d] = std::min(low[d], p[d]);
            high[d] = std::max(high[d], p[d]);
        }
    }
    PrismK2Element result;
    const auto extent = add(high, low, -1);
    result.scale = *std::max_element(extent.begin(), extent.end());
    result.center = add(low, extent, 0.5);
    if (!finite(extent) || !(result.scale > 0) || !finite(result.center)) {
        return Error{"vem/k2/geometry", "unrepresentable prism extent"};
    }
    // Validate a simple CCW ring before quadrature. In particular, positive
    // signed area alone does not exclude crossing or backtracking edges.
    std::vector<std::array<double, 2>> ring;
    for (const auto& p : cell.vertices) {
        const std::array<double, 2> r{(p[0] - result.center[0]) / result.scale,
                                      (p[1] - result.center[1]) / result.scale};
        if (!finite(r)) {
            return Error{"vem/k2/geometry", "unrepresentable footprint scale"};
        }
        ring.push_back(r);
    }
    const auto turn = [](const auto& a, const auto& b, const auto& c) {
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    };
    const auto on_segment = [&](const auto& a, const auto& b, const auto& p) {
        return std::abs(turn(a, b, p)) <= kGeometryTolerance &&
               p[0] >= std::min(a[0], b[0]) - kGeometryTolerance &&
               p[0] <= std::max(a[0], b[0]) + kGeometryTolerance &&
               p[1] >= std::min(a[1], b[1]) - kGeometryTolerance &&
               p[1] <= std::max(a[1], b[1]) + kGeometryTolerance;
    };
    double signed_area = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& a = ring[i];
        const auto& b = ring[(i + 1) % n];
        const auto& c = ring[(i + 2) % n];
        signed_area += a[0] * b[1] - a[1] * b[0];
        for (std::size_t j = i + 1; j < n; ++j) {
            if (std::hypot(ring[j][0] - a[0], ring[j][1] - a[1]) <= kGeometryTolerance) {
                return Error{"vem/k2/geometry", "duplicate or unresolved footprint vertices"};
            }
        }
        if (std::abs(turn(a, b, c)) <= kGeometryTolerance &&
            (b[0] - a[0]) * (c[0] - b[0]) + (b[1] - a[1]) * (c[1] - b[1]) <= 0) {
            return Error{"vem/k2/geometry", "backtracking footprint edge"};
        }
        for (std::size_t j = i + 1; j < n; ++j) {
            if (j == (i + 1) % n || (j + 1) % n == i) {
                continue;
            }
            const auto& d = ring[j];
            const auto& e = ring[(j + 1) % n];
            const double x = turn(a, b, d), y = turn(a, b, e);
            const double u = turn(d, e, a), v = turn(d, e, b);
            const bool straddles_ab = (x > kGeometryTolerance && y < -kGeometryTolerance) ||
                                      (y > kGeometryTolerance && x < -kGeometryTolerance);
            const bool straddles_de = (u > kGeometryTolerance && v < -kGeometryTolerance) ||
                                      (v > kGeometryTolerance && u < -kGeometryTolerance);
            if ((straddles_ab && straddles_de) || on_segment(a, b, d) || on_segment(a, b, e) ||
                on_segment(d, e, a) || on_segment(d, e, b)) {
                return Error{"vem/k2/geometry", "self-intersecting footprint"};
            }
        }
    }
    if (!(signed_area > kGeometryTolerance)) {
        return Error{"vem/k2/geometry", "footprint must have positive CCW area"};
    }
    result.boundary_dofs = 6 * n + 2;
    const std::size_t count = result.boundary_dofs + 1;
    result.dof_points.resize(count);
    for (std::size_t i = 0; i < n; ++i) {
        result.dof_points[i] = {cell.vertices[i][0], cell.vertices[i][1], cell.z0};
        result.dof_points[n + i] = {cell.vertices[i][0], cell.vertices[i][1], cell.z1};
    }
    std::vector<std::array<std::size_t, 2>> edges;
    for (std::size_t layer = 0; layer < 2; ++layer) {
        for (std::size_t i = 0; i < n; ++i) {
            edges.push_back({layer * n + i, layer * n + (i + 1) % n});
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        edges.push_back({i, n + i});
    }
    for (std::size_t i = 0; i < edges.size(); ++i) {
        result.dof_points[2 * n + i] =
            scaled(add(result.dof_points[edges[i][0]], result.dof_points[edges[i][1]]), 0.5);
    }
    std::vector<std::vector<std::size_t>> face_vertices(2);
    for (std::size_t i = n; i-- > 0;) {
        face_vertices[0].push_back(i);
    }
    for (std::size_t i = 0; i < n; ++i) {
        face_vertices[1].push_back(n + i);
        face_vertices.push_back({i, (i + 1) % n, n + (i + 1) % n, n + i});
    }
    for (std::size_t f = 0; f < face_vertices.size(); ++f) {
        const auto& ring = face_vertices[f];
        std::vector<K2Point> corners;
        std::vector<std::size_t> ids = ring;
        for (auto v : ring) {
            corners.push_back(result.dof_points[v]);
        }
        for (std::size_t e = 0; e < ring.size(); ++e) {
            const auto a = ring[e], b = ring[(e + 1) % ring.size()];
            for (std::size_t j = 0; j < edges.size(); ++j) {
                if ((edges[j][0] == a && edges[j][1] == b) ||
                    (edges[j][0] == b && edges[j][1] == a)) {
                    ids.push_back(2 * n + j);
                    break;
                }
            }
        }
        ids.push_back(5 * n + f);
        auto face = make_face(std::move(corners), std::move(ids));
        if (!face) {
            return face.error();
        }
        for (const auto& q : face.value().quadrature) {
            result.dof_points[5 * n + f] =
                add(result.dof_points[5 * n + f], q.point, q.weight / face.value().area);
        }
        result.faces.push_back(std::move(face.value()));
    }
    std::vector<K2Point> base(result.dof_points.begin(), result.dof_points.begin() + n);
    auto base_quadrature = polygon_quadrature(base);
    if (!base_quadrature) {
        return base_quadrature.error();
    }
    for (const auto& q : base_quadrature.value()) {
        for (std::size_t g = 0; g < kGaussX.size(); ++g) {
            auto p = q.point;
            p[2] = cell.z0 + extent[2] * kGaussX[g];
            const double weight = q.weight * extent[2] * kGaussW[g];
            result.quadrature.push_back({p, weight});
            result.volume += weight;
        }
    }
    if (!std::isfinite(result.volume) || !(result.volume > 0)) {
        return Error{"vem/k2/geometry", "zero or nonfinite prism volume"};
    }
    result.dof_points.back() = result.center;
    K2Matrix mass(10, 10), linear_mass(4, 4);
    for (const auto& q : result.quadrature) {
        const auto m = monomials(normalized(q.point, result.center, result.scale));
        for (std::size_t i = 0; i < 10; ++i) {
            for (std::size_t j = 0; j < 10; ++j) {
                mass(i, j) += q.weight * m[i] * m[j];
            }
        }
    }
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t j = 0; j < 4; ++j) {
            linear_mass(i, j) = mass(i, j);
        }
    }
    result.polynomial_dofs = K2Matrix(count, 10);
    for (std::size_t a = 0; a < 5 * n; ++a) {
        const auto m = monomials(normalized(result.dof_points[a], result.center, result.scale));
        for (std::size_t i = 0; i < 10; ++i) {
            result.polynomial_dofs(a, i) = m[i];
        }
    }
    std::array<K2Matrix, 3> gradient_rhs{
        K2Matrix(4, count), K2Matrix(4, count), K2Matrix(4, count)};
    for (const auto& face : result.faces) {
        const auto mean_id = face.dofs.back();
        for (std::size_t g = 0; g < face.quadrature.size(); ++g) {
            const auto& q = face.quadrature[g];
            const auto m = monomials(normalized(q.point, result.center, result.scale));
            for (std::size_t i = 0; i < 10; ++i) {
                result.polynomial_dofs(mean_id, i) += q.weight * m[i] / face.area;
            }
            for (std::size_t d = 0; d < 3; ++d) {
                for (std::size_t i = 0; i < 4; ++i) {
                    for (std::size_t a = 0; a < face.dofs.size(); ++a) {
                        gradient_rhs[d](i, face.dofs[a]) +=
                            q.weight * face.normal[d] * m[i] * face.integration_values(g, a);
                    }
                }
            }
        }
    }
    std::array<K2Matrix, 3> derivative{K2Matrix(4, 10), K2Matrix(4, 10), K2Matrix(4, 10)};
    for (std::size_t d = 0; d < 3; ++d) {
        gradient_rhs[d](d + 1, count - 1) -= result.volume / result.scale;
        for (std::size_t j = 0; j < 10; ++j) {
            if (kPowers[j][d] == 0) {
                continue;
            }
            auto power = kPowers[j];
            --power[d];
            for (std::size_t i = 0; i < 4; ++i) {
                if (power == kPowers[i]) {
                    derivative[d](i, j) = kPowers[j][d] / result.scale;
                }
            }
        }
        auto projection = solve(linear_mass, gradient_rhs[d]);
        if (!projection) {
            return Error{"vem/k2/gradient-projector", "singular volume P1 mass matrix"};
        }
        result.gradient_projection[d] = std::move(*projection);
    }
    for (std::size_t i = 0; i < 10; ++i) {
        result.polynomial_dofs(count - 1, i) = mass(0, i) / result.volume;
    }
    K2Matrix gram(10, 10), rhs(10, count);
    for (std::size_t d = 0; d < 3; ++d) {
        const auto dt = transpose(derivative[d]);
        const auto gd = multiply(multiply(dt, linear_mass), derivative[d]);
        const auto rd = multiply(dt, gradient_rhs[d]);
        for (std::size_t i = 0; i < gram.values.size(); ++i) {
            gram.values[i] += gd.values[i];
        }
        for (std::size_t i = 0; i < rhs.values.size(); ++i) {
            rhs.values[i] += rd.values[i];
        }
    }
    for (std::size_t j = 0; j < 10; ++j) {
        gram(0, j) = mass(0, j);
    }
    rhs(0, count - 1) = result.volume;
    auto projection = solve(gram, rhs);
    if (!projection || !reproduction(*projection, result.polynomial_dofs)) {
        return Error{"vem/k2/displacement-projector", "P2 reproduction or factorization failed"};
    }
    result.displacement_projection = std::move(*projection);
    // Green's identity: M1*G_d = integral_boundary m1*v*n_d
    // - integral_cell v*partial_d(m1). For k=2 the second term uses the cell mean.
    // The equivalent-projector enhancement makes Pi0_2 = PiNabla_2 here.
    const double mu = cell.young / (2 * (1 + cell.poisson));
    const double lambda = cell.young * cell.poisson / ((1 + cell.poisson) * (1 - 2 * cell.poisson));
    result.stiffness = K2Matrix(3 * count, 3 * count);
    std::array<std::array<K2Matrix, 3>, 3> h;
    for (std::size_t d = 0; d < 3; ++d) {
        for (std::size_t e = 0; e < 3; ++e) {
            h[d][e] = multiply(multiply(transpose(result.gradient_projection[d]), linear_mass),
                               result.gradient_projection[e]);
        }
    }
    if (cell.C) {
        // Each displacement derivative contributes once to engineering strain.
        // Rows are displacement components, columns derivative directions;
        // entries use the supplied (xx,yy,zz,yz,xz,xy) order.
        constexpr std::array<std::array<std::size_t, 3>, 3> slot{{{0, 5, 4}, {5, 1, 3}, {4, 3, 2}}};
        for (std::size_t a = 0; a < count; ++a)
            for (std::size_t b = 0; b < count; ++b)
                for (std::size_t d = 0; d < 3; ++d)
                    for (std::size_t e = 0; e < 3; ++e)
                        for (std::size_t k = 0; k < 3; ++k)
                            for (std::size_t l = 0; l < 3; ++l)
                                result.stiffness(3 * a + d, 3 * b + e) +=
                                    (*cell.C)[6 * slot[d][k] + slot[e][l]] * h[k][l](a, b);
    } else {
        // Isotropic elasticity: lambda*(div u,div v) + 2*mu*(eps u,eps v).
        for (std::size_t a = 0; a < count; ++a) {
            for (std::size_t b = 0; b < count; ++b) {
                const double diagonal = mu * (h[0][0](a, b) + h[1][1](a, b) + h[2][2](a, b));
                for (std::size_t d = 0; d < 3; ++d) {
                    for (std::size_t e = 0; e < 3; ++e) {
                        result.stiffness(3 * a + d, 3 * b + e) =
                            lambda * h[d][e](a, b) + mu * h[e][d](a, b) + (d == e ? diagonal : 0);
                    }
                }
            }
        }
    }
    auto residual = multiply(result.polynomial_dofs, result.displacement_projection);
    for (std::size_t a = 0; a < count; ++a) {
        for (std::size_t b = 0; b < count; ++b) {
            residual(a, b) = (a == b ? 1.0 : 0.0) - residual(a, b);
        }
    }
    // Dof means are normalized. E*|K|/h^2 has stiffness units in 3D and
    // stabilizes only ker(Pi2), so every quadratic and rigid mode is untouched.
    double young = cell.young;
    if (cell.C) {
        const auto& C = *cell.C;
        const double normal = C[0] + C[7] + C[14];
        const double coupling = C[1] + C[2] + C[8];
        const double kappa = (normal + 2 * coupling) / 9;
        const double shear = (normal - coupling + 3 * (C[21] + C[28] + C[35])) / 15;
        const double denominator = 3 * kappa + shear;
        if (!std::isfinite(kappa) || !(kappa > 0) || !std::isfinite(shear) || !(shear > 0) ||
            !std::isfinite(denominator) || !(denominator > 0)) {
            return Error{"vem/k2/material", "require finite positive Voigt moduli and denominator"};
        }
        young = 9 * kappa * shear / denominator;
        // Even positive finite averages can overflow or underflow in Eeq.
        // Fail closed rather than lose coercivity on ker(Pi2).
        if (!std::isfinite(young) || !(young > 0)) {
            return Error{"vem/k2/material", "require finite positive Voigt stabilization modulus"};
        }
    }
    const double stabilization = young * result.volume / (result.scale * result.scale);
    if (cell.C && (!std::isfinite(stabilization) || !(stabilization > 0))) {
        return Error{"vem/k2/material", "require finite positive supplied-C stabilization scale"};
    }
    const auto penalty = multiply(transpose(residual), residual);
    for (std::size_t a = 0; a < count; ++a) {
        for (std::size_t b = 0; b < count; ++b) {
            for (std::size_t d = 0; d < 3; ++d) {
                result.stiffness(3 * a + d, 3 * b + d) += stabilization * penalty(a, b);
            }
        }
    }
    // Condense the three cell means by an actual Schur complement.
    const std::size_t boundary = 3 * result.boundary_dofs;
    K2Matrix interior(3, 3), coupling(3, boundary);
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            interior(i, j) = result.stiffness(boundary + i, boundary + j);
        }
        for (std::size_t j = 0; j < boundary; ++j) {
            coupling(i, j) = -result.stiffness(boundary + i, j);
        }
    }
    auto inverse = solve(interior, identity(3));
    if (!inverse) {
        return Error{"vem/k2/condensation", "singular cell-mean block"};
    }
    result.inverse_cell = std::move(*inverse);
    result.cell_from_boundary = multiply(result.inverse_cell, coupling);
    result.condensed_stiffness = K2Matrix(boundary, boundary);
    for (std::size_t i = 0; i < boundary; ++i) {
        for (std::size_t j = 0; j < boundary; ++j) {
            double value = result.stiffness(i, j);
            for (std::size_t d = 0; d < 3; ++d) {
                value += result.stiffness(i, boundary + d) * result.cell_from_boundary(d, j);
            }
            result.condensed_stiffness(i, j) = value;
        }
    }
    if (!valid(result.stiffness) || !valid(result.condensed_stiffness)) {
        return Error{"vem/k2/assembly", "nonfinite elasticity matrix"};
    }
    return result;
}

Expected<std::vector<double>> prism_k2_body_load(const PrismK2Element& element,
                                                 const K2Field& body) {
    if (!body || !valid(element.displacement_projection) ||
        element.displacement_projection.rows != 10) {
        return Error{"vem/k2/load", "missing body field or invalid element projector"};
    }
    std::vector<double> load(3 * element.displacement_projection.cols);
    for (const auto& q : element.quadrature) {
        const auto f = body(q.point);
        if (!finite(f)) {
            return Error{"vem/k2/load", "nonfinite body force"};
        }
        const auto m = monomials(normalized(q.point, element.center, element.scale));
        for (std::size_t a = 0; a < element.displacement_projection.cols; ++a) {
            double value = 0;
            for (std::size_t i = 0; i < 10; ++i) {
                value += m[i] * element.displacement_projection(i, a);
            }
            for (std::size_t d = 0; d < 3; ++d) {
                load[3 * a + d] += q.weight * value * f[d];
            }
        }
    }
    if (!finite(load)) {
        return Error{"vem/k2/load", "nonfinite integrated body force"};
    }
    return load;
}
Expected<std::vector<double>>
prism_k2_face_load(const PrismK2Element& element, std::size_t face_id, const K2Field& traction) {
    if (!traction || face_id >= element.faces.size()) {
        return Error{"vem/k2/load", "missing traction or invalid face index"};
    }
    const auto& face = element.faces[face_id];
    std::vector<double> load(3 * (element.boundary_dofs + 1));
    for (std::size_t g = 0; g < face.quadrature.size(); ++g) {
        const auto f = traction(face.quadrature[g].point);
        if (!finite(f)) {
            return Error{"vem/k2/load", "nonfinite traction"};
        }
        for (std::size_t a = 0; a < face.dofs.size(); ++a) {
            for (std::size_t d = 0; d < 3; ++d) {
                load[3 * face.dofs[a] + d] +=
                    face.quadrature[g].weight * f[d] * face.integration_values(g, a);
            }
        }
    }
    if (!finite(load)) {
        return Error{"vem/k2/load", "nonfinite integrated traction"};
    }
    return load;
}
Expected<std::vector<double>> prism_k2_condense_load(const PrismK2Element& element,
                                                     std::span<const double> load) {
    const std::size_t boundary = 3 * element.boundary_dofs;
    if (!valid_condensation(element) || load.size() != boundary + 3 || !finite(load)) {
        return Error{"vem/k2/condensation", "full load size mismatch or nonfinite load"};
    }
    std::vector<double> reduced(load.begin(), load.begin() + boundary);
    // Kbi*Kii^-1 = -cell_from_boundary^T by symmetry.
    for (std::size_t i = 0; i < boundary; ++i) {
        for (std::size_t d = 0; d < 3; ++d) {
            reduced[i] += element.cell_from_boundary(d, i) * load[boundary + d];
        }
    }
    if (!finite(reduced)) {
        return Error{"vem/k2/condensation", "nonfinite condensed load"};
    }
    return reduced;
}
Expected<std::array<double, 3>> prism_k2_recover_mean(const PrismK2Element& element,
                                                      std::span<const double> boundary,
                                                      std::span<const double> load) {
    const std::size_t count = 3 * element.boundary_dofs;
    if (!valid_condensation(element) || boundary.size() != count || load.size() != count + 3 ||
        !finite(boundary) || !finite(load)) {
        return Error{"vem/k2/condensation", "recovery size mismatch or nonfinite data"};
    }
    K2Point result{};
    for (std::size_t d = 0; d < 3; ++d) {
        for (std::size_t i = 0; i < count; ++i) {
            result[d] += element.cell_from_boundary(d, i) * boundary[i];
        }
        for (std::size_t e = 0; e < 3; ++e) {
            result[d] += element.inverse_cell(d, e) * load[count + e];
        }
    }
    if (!finite(result)) {
        return Error{"vem/k2/condensation", "nonfinite recovered cell mean"};
    }
    return result;
}
} // namespace chipcae::fem::detail
