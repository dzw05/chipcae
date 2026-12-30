#include "chipcae/solvers/fem/product_thermoelastic.hpp"

#include "chipcae/solvers/fvm/temperature_map.hpp"
#include "colgmg_highar.hpp"
#include "product_gamg_column_smoother.hpp"
#include "product_k2_stress.hpp"
#include "vem_prism.hpp"
#include "vem_prism_k2.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <numeric>
#include <petscksp.h>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sys/resource.h>

namespace chipcae::solvers::fem::product {
namespace internal {
#if defined(CHIPCAE_FEM_TEST_HOOKS)
// Use the production formatter; the hook copy must not define it again.
std::string format_solver_diag(int reason,
                               int iterations,
                               double ksp_residual,
                               double true_residual,
                               const std::string& pc,
                               int levels,
                               double operator_complexity,
                               double setup_s,
                               double solve_s,
                               double rss_assembly,
                               double rss_setup,
                               double rss_solve,
                               double rhs_norm);
#else
std::string format_solver_diag(int reason,
                               int iterations,
                               double ksp_residual,
                               double true_residual,
                               const std::string& pc,
                               int levels,
                               double operator_complexity,
                               double setup_s,
                               double solve_s,
                               double rss_assembly,
                               double rss_setup,
                               double rss_solve,
                               double rhs_norm) {
    // A zero RHS norm has no relative residual; retain the absolute values.
    if (rhs_norm > 0) {
        ksp_residual /= rhs_norm;
        true_residual /= rhs_norm;
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << "KSP/PC failed explicit product solver contract reason=" << reason
        << " iterations=" << iterations << " ksp_residual=" << ksp_residual
        << " true_residual=" << true_residual << " pc=" << pc << " levels=" << levels
        << " operator_complexity=" << operator_complexity << " setup_s=" << setup_s
        << " solve_s=" << solve_s << " rss_after_assembly_mib=" << rss_assembly
        << " rss_after_setup_mib=" << rss_setup << " rss_after_solve_mib=" << rss_solve;
    return out.str();
}
#endif
} // namespace internal
namespace {
namespace vk = chipcae::fem::detail;
using mesh::Error;
constexpr double kTraceTolerance = 1e-14;
constexpr double kGeometryTolerance = 2e-11;
constexpr double kRtol = 1e-11, kResidualDoor = 1e-7;
constexpr int kTrueResidualRestarts = 3; // #583 bounded true-residual continuation
constexpr int kMaxIterations = 1000;
using Ring = std::vector<Point>;
using Key = std::vector<double>;
struct Local {
    vk::K2Matrix stiffness;
    std::vector<double> load;
    std::vector<Point> nodes;
    std::vector<Ring> faces;
    std::vector<std::vector<std::size_t>> face_nodes;
    std::vector<vk::K2QuadraturePoint> quadrature;
    std::optional<vk::PrismK2Element> k2;
};
[[noreturn]] void fail(const std::string& message) {
    throw std::runtime_error(message);
}
void check(PetscErrorCode code) {
    if (code)
        fail("PETSc error " + std::to_string(code));
}
Key point_key(Point p) {
    Key k{0};
    for (auto x : p)
        k.push_back(x == 0 ? 0 : x);
    return k;
}
Key face_key(Ring ring) {
    for (auto& p : ring)
        for (auto& x : p)
            if (x == 0)
                x = 0;
    std::sort(ring.begin(), ring.end());
    Key k{1};
    for (const auto& p : ring)
        k.insert(k.end(), p.begin(), p.end());
    return k;
}
double distance(Point a, Point b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}
std::array<double, 36> elasticity(Material m) {
    if (m.C) {
        constexpr std::array<std::size_t, 6> order{0, 1, 2, 5, 3, 4};
        std::array<double, 36> c{};
        for (std::size_t i = 0; i < 6; ++i)
            for (std::size_t j = 0; j < 6; ++j)
                c[6 * i + j] = (*m.C)[6 * order[i] + order[j]];
        return c;
    }
    if (!std::isfinite(m.young) || !std::isfinite(m.poisson) || !std::isfinite(m.alpha) ||
        !(m.young > 0) || !(m.poisson > -1 && m.poisson < .5))
        fail("invalid isotropic material");
    const auto mu = m.young / (2 * (1 + m.poisson)),
               lambda = m.young * m.poisson / ((1 + m.poisson) * (1 - 2 * m.poisson));
    std::array<double, 36> c{};
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            c[6 * i + j] = lambda + (i == j ? 2 * mu : 0);
    for (std::size_t i = 3; i < 6; ++i)
        c[6 * i + i] = mu;
    return c;
}
// Stress in the internal engineering order (xx,yy,zz,xy,yz,xz).
std::array<double, 6> thermal_stress(const std::array<double, 36>& C,
                                     const std::array<double, 3>& alpha) {
    std::array<double, 6> stress{};
    for (std::size_t i = 0; i < 6; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            stress[i] += C[6 * i + j] * alpha[j];
    return stress;
}
// Engineering strain order xx,yy,zz,xy,yz,xz.
std::array<double, 6> strain(Point grad, std::size_t d) {
    if (d == 0)
        return {grad[0], 0, 0, grad[1], 0, grad[2]};
    if (d == 1)
        return {0, grad[1], 0, grad[0], grad[2], 0};
    return {0, 0, grad[2], 0, grad[1], grad[0]};
}
std::array<double, 3> shape(double t) {
    return {2 * t * t - 3 * t + 1, 4 * t * (1 - t), 2 * t * t - t};
}
std::array<double, 3> derivative(double t) {
    return {4 * t - 3, 4 - 8 * t, 4 * t - 1};
}
Point lower(const Cell& c) {
    return {c.footprint[0][0], c.footprint[0][1], c.z0};
}
Point upper(const Cell& c) {
    return {c.footprint[2][0], c.footprint[2][1], c.z1};
}
void hex_basis(const Cell& c, Point p, std::vector<Point>& grads, std::vector<double>& values) {
    auto lo = lower(c), hi = upper(c);
    std::array<std::array<double, 3>, 3> n, d;
    for (std::size_t a = 0; a < 3; ++a) {
        const auto t = (p[a] - lo[a]) / (hi[a] - lo[a]);
        n[a] = shape(t);
        d[a] = derivative(t);
    }
    grads.resize(27);
    values.resize(27);
    for (std::size_t k = 0; k < 3; ++k)
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t i = 0; i < 3; ++i) {
                auto q = i + 3 * j + 9 * k;
                values[q] = n[0][i] * n[1][j] * n[2][k];
                grads[q] = {d[0][i] * n[1][j] * n[2][k] / (hi[0] - lo[0]),
                            n[0][i] * d[1][j] * n[2][k] / (hi[1] - lo[1]),
                            n[0][i] * n[1][j] * d[2][k] / (hi[2] - lo[2])};
            }
}
Local geometry(const Cell& c) {
    if (c.footprint.size() < 3 || !std::isfinite(c.z0) || !std::isfinite(c.z1) || !(c.z1 > c.z0))
        fail("invalid prism geometry");
    for (const auto& p : c.footprint)
        for (auto x : p)
            if (!std::isfinite(x))
                fail("nonfinite prism geometry");
    Local l;
    if (c.kind != Kind::Hex27) {
        // This k=2 element supplies positive physical quadrature for both VEM
        // orders. It does not supply the k=1 stiffness or its temperature load.
        auto e = vk::prism_element_k2({c.footprint,
                                       c.z0,
                                       c.z1,
                                       c.material.young,
                                       c.material.poisson,
                                       c.material.C,
                                       c.material.alpha3});
        if (!e)
            fail(e.error().reason);
        l.quadrature = e.value().quadrature;
        if (c.kind == Kind::Prism2) {
            l.k2 = std::move(e.value());
            l.nodes.assign(l.k2->dof_points.begin(),
                           l.k2->dof_points.begin() +
                               static_cast<std::ptrdiff_t>(l.k2->boundary_dofs));
            for (const auto& f : l.k2->faces) {
                l.faces.push_back(f.corners);
                l.face_nodes.push_back(f.dofs);
            }
        } else {
            const auto n = c.footprint.size();
            for (auto z : {c.z0, c.z1})
                for (auto p : c.footprint)
                    l.nodes.push_back({p[0], p[1], z});
            for (std::size_t f = 0; f < n + 2; ++f) {
                std::vector<std::size_t> ids;
                if (f < 2)
                    for (std::size_t i = 0; i < n; ++i)
                        ids.push_back(i + f * n);
                else {
                    auto i = f - 2, j = (i + 1) % n;
                    ids = {i, j, n + j, n + i};
                }
                Ring face;
                for (auto i : ids)
                    face.push_back(l.nodes[i]);
                l.faces.push_back(std::move(face));
                l.face_nodes.push_back(std::move(ids));
            }
        }
    } else {
        if (c.footprint.size() != 4)
            fail("Hex27 requires a rectangular footprint");
        auto lo = lower(c), hi = upper(c);
        if (!(hi[0] > lo[0] && hi[1] > lo[1]) ||
            c.footprint[1] != std::array<double, 2>{hi[0], lo[1]} ||
            c.footprint[3] != std::array<double, 2>{lo[0], hi[1]})
            fail("Hex27 requires axis-aligned box geometry");
        for (std::size_t k = 0; k < 3; ++k)
            for (std::size_t j = 0; j < 3; ++j)
                for (std::size_t i = 0; i < 3; ++i)
                    l.nodes.push_back({lo[0] + (hi[0] - lo[0]) * static_cast<double>(i) / 2,
                                       lo[1] + (hi[1] - lo[1]) * static_cast<double>(j) / 2,
                                       lo[2] + (hi[2] - lo[2]) * static_cast<double>(k) / 2});
        for (std::size_t axis = 0; axis < 3; ++axis)
            for (std::size_t side = 0; side < 2; ++side) {
                std::vector<std::size_t> ids;
                for (std::size_t j = 0; j < 3; ++j)
                    for (std::size_t i = 0; i < 3; ++i) {
                        std::array<std::size_t, 3> a{};
                        a[axis] = 2 * side;
                        a[(axis + 1) % 3] = i;
                        a[(axis + 2) % 3] = j;
                        ids.push_back(a[0] + 3 * a[1] + 9 * a[2]);
                    }
                l.faces.push_back(
                    {l.nodes[ids[0]], l.nodes[ids[2]], l.nodes[ids[8]], l.nodes[ids[6]]});
                l.face_nodes.push_back(std::move(ids));
            }
        const double r = std::sqrt(3.0 / 5);
        const std::array<double, 3> x{(1 - r) / 2, .5, (1 + r) / 2}, w{5.0 / 18, 4.0 / 9, 5.0 / 18};
        const double v = (hi[0] - lo[0]) * (hi[1] - lo[1]) * (hi[2] - lo[2]);
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = 0; j < 3; ++j)
                for (std::size_t k = 0; k < 3; ++k)
                    l.quadrature.push_back({{lo[0] + (hi[0] - lo[0]) * x[i],
                                             lo[1] + (hi[1] - lo[1]) * x[j],
                                             lo[2] + (hi[2] - lo[2]) * x[k]},
                                            v * w[i] * w[j] * w[k]});
    }
    return l;
}
void assemble(Local& l,
              const Cell& c,
              std::span<const double> delta_temperature,
              const Problem& p) {
    const auto C = elasticity(c.material);
    const std::size_t n = l.nodes.size(), dim = 3 * n;
    if (c.kind == Kind::Prism1) {
        double t = 0, v = 0;
        for (std::size_t q = 0; q < delta_temperature.size(); ++q) {
            t += delta_temperature[q] * l.quadrature[q].weight;
            v += l.quadrature[q].weight;
        }
        auto e = vk::prism_element({c.footprint,
                                    c.z0,
                                    c.z1,
                                    {c.material.young, c.material.poisson, c.material.alpha},
                                    c.eta,
                                    t / v,
                                    c.material.C,
                                    c.material.alpha3});
        if (!e)
            fail(e.error().reason);
        l.stiffness = vk::K2Matrix(dim, dim);
        l.load.resize(dim);
        for (std::size_t i = 0; i < dim; ++i) {
            l.load[i] = e.value().thermal_load[static_cast<int>(i)];
            for (std::size_t j = 0; j < dim; ++j)
                l.stiffness(i, j) = e.value().stiffness(static_cast<int>(i), static_cast<int>(j));
        }
        if (p.body) {
            // Integrate b against the affine displacement projection. Derive
            // evaluation weights from the physical P1 nodal moment matrix;
            // the kernel's projector supplies both rigid and strain modes.
            Point center{};
            for (auto x : l.nodes)
                for (std::size_t a = 0; a < 3; ++a)
                    center[a] += x[a] / static_cast<double>(n);
            double scale = 0;
            for (auto x : l.nodes)
                scale = std::max(scale, distance(x, center));
            mfem::DenseMatrix moments(4);
            moments = 0.0;
            std::vector<std::array<double, 4>> basis;
            for (auto x : l.nodes) {
                std::array<double, 4> row{1,
                                          (x[0] - center[0]) / scale,
                                          (x[1] - center[1]) / scale,
                                          (x[2] - center[2]) / scale};
                basis.push_back(row);
                for (int a = 0; a < 4; ++a)
                    for (int b = 0; b < 4; ++b)
                        moments(a, b) +=
                            row[static_cast<std::size_t>(a)] * row[static_cast<std::size_t>(b)];
            }
            mfem::DenseMatrixInverse inverse(moments);
            for (const auto& q : l.quadrature) {
                mfem::Vector monomial(4), dual(4);
                monomial[0] = 1;
                for (int a = 0; a < 3; ++a)
                    monomial[a + 1] = (q.point[static_cast<std::size_t>(a)] -
                                       center[static_cast<std::size_t>(a)]) /
                                      scale;
                inverse.Mult(monomial, dual);
                auto body = p.body(q.point);
                for (std::size_t i = 0; i < dim; ++i)
                    for (std::size_t vtx = 0; vtx < n; ++vtx) {
                        double w = 0;
                        for (std::size_t a = 0; a < 4; ++a)
                            w += dual[static_cast<int>(a)] * basis[vtx][a];
                        for (std::size_t d = 0; d < 3; ++d)
                            l.load[i] += q.weight * body[d] * w *
                                         e.value().affine_projection(static_cast<int>(3 * vtx + d),
                                                                     static_cast<int>(i));
                    }
            }
        }
        return;
    }
    const auto full_dim = l.k2 ? 3 * (l.k2->boundary_dofs + 1) : dim;
    vk::K2Matrix K(full_dim, full_dim);
    std::vector<double> f(full_dim);
    if (l.k2)
        K = l.k2->stiffness;
    const auto stress =
        c.material.C ? thermal_stress(C, c.material.alpha3) : std::array<double, 6>{};
    for (std::size_t q = 0; q < delta_temperature.size(); ++q) {
        const auto& qp = l.quadrature[q];
        std::vector<Point> gradients;
        std::vector<double> values;
        if (!l.k2)
            hex_basis(c, qp.point, gradients, values);
        std::array<double, 4> monomial{1, 0, 0, 0};
        if (l.k2)
            for (std::size_t a = 0; a < 3; ++a)
                monomial[a + 1] = (qp.point[a] - l.k2->center[a]) / l.k2->scale;
        std::vector<std::array<double, 6>> B(full_dim);
        for (std::size_t i = 0; i < full_dim; ++i) {
            if (l.k2) {
                Point grad{};
                for (std::size_t a = 0; a < 3; ++a)
                    for (std::size_t m = 0; m < 4; ++m)
                        grad[a] += l.k2->gradient_projection[a](m, i / 3) * monomial[m];
                B[i] = strain(grad, i % 3);
            } else
                B[i] = strain(gradients[i / 3], i % 3);
            if (c.material.C) {
                double value = 0;
                for (std::size_t a = 0; a < 6; ++a)
                    value += B[i][a] * stress[a];
                f[i] += qp.weight * value * delta_temperature[q];
            } else {
                const double beta =
                    c.material.young * c.material.alpha / (1 - 2 * c.material.poisson);
                f[i] += qp.weight * beta * delta_temperature[q] * (B[i][0] + B[i][1] + B[i][2]);
            }
        }
        if (!l.k2)
            for (std::size_t i = 0; i < full_dim; ++i)
                for (std::size_t j = 0; j < full_dim; ++j)
                    for (std::size_t a = 0; a < 6; ++a)
                        for (std::size_t b = 0; b < 6; ++b)
                            K(i, j) += qp.weight * B[i][a] * C[6 * a + b] * B[j][b];
        if (p.body && !l.k2) {
            auto b = p.body(qp.point);
            for (std::size_t i = 0; i < dim; ++i)
                f[i] += qp.weight * values[i / 3] * b[i % 3];
        }
    }
    if (l.k2) {
        if (p.body) {
            auto body = vk::prism_k2_body_load(*l.k2, p.body);
            if (!body)
                fail(body.error().reason);
            for (std::size_t i = 0; i < f.size(); ++i)
                f[i] += body.value()[i];
        }
        auto condensed = vk::prism_k2_condense_load(*l.k2, f);
        if (!condensed)
            fail(condensed.error().reason);
        l.stiffness = l.k2->condensed_stiffness;
        l.load = std::move(condensed.value());
    } else {
        l.stiffness = std::move(K);
        l.load = std::move(f);
    }
}
// Conservative completeness check for unmatched planar faces. A positive-area
// overlap without the exact shared ring has no supported trace on this tree.
// The x-sorted broad phase avoids comparing spatially separated face pairs.
struct FaceBounds {
    std::size_t cell, face;
    Point lo, hi;
};
bool interior(const std::array<double, 2>& p, const std::vector<std::array<double, 2>>& ring) {
    bool in = false;
    for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const auto a = ring[j], b = ring[i];
        const auto cross = (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]);
        if (std::abs(cross) <= kTraceTolerance && p[0] >= std::min(a[0], b[0]) - kTraceTolerance &&
            p[0] <= std::max(a[0], b[0]) + kTraceTolerance &&
            p[1] >= std::min(a[1], b[1]) - kTraceTolerance &&
            p[1] <= std::max(a[1], b[1]) + kTraceTolerance)
            return false;
        if ((a[1] > p[1]) != (b[1] > p[1]) &&
            p[0] < (b[0] - a[0]) * (p[1] - a[1]) / (b[1] - a[1]) + a[0])
            in = !in;
    }
    return in;
}
bool unsupported_overlap(const std::vector<Local>& cells) {
    std::vector<FaceBounds> faces;
    for (std::size_t c = 0; c < cells.size(); ++c)
        for (std::size_t f = 0; f < cells[c].faces.size(); ++f) {
            auto lo = cells[c].faces[f].front(), hi = lo;
            for (auto x : cells[c].faces[f])
                for (std::size_t d = 0; d < 3; ++d) {
                    lo[d] = std::min(lo[d], x[d]);
                    hi[d] = std::max(hi[d], x[d]);
                }
            faces.push_back({c, f, lo, hi});
        }
    std::sort(
        faces.begin(), faces.end(), [](const auto& a, const auto& b) { return a.lo[0] < b.lo[0]; });
    for (std::size_t i = 0; i < faces.size(); ++i)
        for (std::size_t j = i + 1;
             j < faces.size() && faces[j].lo[0] <= faces[i].hi[0] + kTraceTolerance;
             ++j) {
            const auto& a = faces[i];
            const auto& b = faces[j];
            if (a.cell == b.cell)
                continue;
            bool boxes_touch = true;
            for (std::size_t d = 0; d < 3; ++d)
                boxes_touch &=
                    a.lo[d] <= b.hi[d] + kTraceTolerance && b.lo[d] <= a.hi[d] + kTraceTolerance;
            if (!boxes_touch)
                continue;
            const auto& ar = cells[a.cell].faces[a.face];
            const auto& br = cells[b.cell].faces[b.face];
            if (face_key(ar) == face_key(br))
                continue;
            Point normal{};
            for (std::size_t k = 1; k + 1 < ar.size(); ++k) {
                Point u{}, v{};
                for (std::size_t d = 0; d < 3; ++d) {
                    u[d] = ar[k][d] - ar[0][d];
                    v[d] = ar[k + 1][d] - ar[0][d];
                }
                normal[0] += u[1] * v[2] - u[2] * v[1];
                normal[1] += u[2] * v[0] - u[0] * v[2];
                normal[2] += u[0] * v[1] - u[1] * v[0];
            }
            const auto length = std::hypot(normal[0], normal[1], normal[2]);
            if (!(length > 0))
                return true;
            for (auto& v : normal)
                v /= length;
            bool coplanar = true;
            for (auto p : br) {
                double d = 0;
                for (std::size_t k = 0; k < 3; ++k)
                    d += normal[k] * (p[k] - ar[0][k]);
                coplanar &= std::abs(d) <= kTraceTolerance;
            }
            if (!coplanar)
                continue;
            const auto drop = static_cast<std::size_t>(
                std::max_element(normal.begin(),
                                 normal.end(),
                                 [](auto x, auto y) { return std::abs(x) < std::abs(y); }) -
                normal.begin());
            auto project = [drop](const Ring& r) {
                std::vector<std::array<double, 2>> out;
                for (auto p : r)
                    out.push_back({p[(drop + 1) % 3], p[(drop + 2) % 3]});
                return out;
            };
            const auto ap = project(ar), bp = project(br);
            auto witness = [](const auto& x, const auto& y) {
                std::array<double, 2> center{};
                for (std::size_t k = 0; k < x.size(); ++k) {
                    if (interior(x[k], y))
                        return true;
                    center[0] += x[k][0] / static_cast<double>(x.size());
                    center[1] += x[k][1] / static_cast<double>(x.size());
                    const auto next = x[(k + 1) % x.size()];
                    if (interior({(x[k][0] + next[0]) / 2, (x[k][1] + next[1]) / 2}, y))
                        return true;
                }
                return interior(center, x) && interior(center, y);
            };
            if (witness(ap, bp) || witness(bp, ap))
                return true;
        }
    return false;
}
struct PetscObjects {
    Mat matrix{};
    Vec rhs{}, solution{}, residual{};
    KSP ksp{};
    MatNullSpace modes{};
    PetscOptions options{}, ksp_options{};
    ~PetscObjects() {
        KSPDestroy(&ksp);
        VecDestroy(&rhs);
        VecDestroy(&solution);
        VecDestroy(&residual);
        MatDestroy(&matrix);
        MatNullSpaceDestroy(&modes);
        PetscOptionsDestroy(&options);
        PetscOptionsDestroy(&ksp_options);
    }
};
double norm(std::span<const double> v) {
    double n = 0;
    for (auto x : v)
        n = std::hypot(n, x);
    return n;
}
using Observer = std::function<void(bool, Mat, Vec, Vec, KSP)>;
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
double peak_rss_mib() {
    // ru_maxrss is the cumulative process high-water mark at each stage, not
    // current resident storage or an allocation delta. Linux: KiB; macOS: bytes.
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return std::numeric_limits<double>::quiet_NaN();
#if defined(__APPLE__)
    return static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#else
    return static_cast<double>(usage.ru_maxrss) / 1024;
#endif
}
constexpr std::array<const char*, 5> diagnostic_options{"-vem_ksp_monitor_true_residual",
                                                        "-vem_ksp_view",
                                                        "-vem_ksp_converged_reason",
                                                        "-vem_ksp_compute_eigenvalues",
                                                        "-vem_ksp_compute_singularvalues"};
void validate_vem_options() {
    char* all{};
    check(PetscOptionsGetAll(nullptr, &all));
    const auto release = [](char* value) { PetscFree(value); };
    const std::unique_ptr<char, decltype(release)> owned(all, release);
    std::istringstream options(all ? all : "");
    std::string name;
    while (options >> name) {
        if (!name.starts_with("-vem_"))
            continue;
        // GetAll serializes values as well; inspect actual keys only.
        PetscBool present{};
        check(PetscOptionsHasName(nullptr, nullptr, name.c_str(), &present));
        if (present && std::find(diagnostic_options.begin(), diagnostic_options.end(), name) ==
                           diagnostic_options.end())
            fail("diagnostic options may not change KSP/PC");
    }
}
void copy_diagnostic_options(PetscOptions options) {
    for (const auto* name : diagnostic_options) {
        PetscBool present{};
        const char* value{};
        check(PetscOptionsFindPair(nullptr, nullptr, name, &value, &present));
        if (present)
            check(PetscOptionsSetValue(options, name, value));
    }
}
void gamg_hierarchy(PC pc, Mat fine, int& levels, double& complexity) {
    // PETSc 3.26 has no PCGAMGGetGrids. GAMG exposes its hierarchy through the
    // public PCMG API; level 0 is coarse, level count-1 is the fine operator.
    PetscInt count{};
    check(PCMGGetLevels(pc, &count));
    MatInfo info{};
    check(MatGetInfo(fine, MAT_LOCAL, &info));
    const double fine_nnz = info.nz_used;
    double total = fine_nnz;
    for (PetscInt level = 0; level + 1 < count; ++level) {
        KSP smoother{};
        if (level == 0)
            check(PCMGGetCoarseSolve(pc, &smoother));
        else
            check(PCMGGetSmoother(pc, level, &smoother));
        Mat coarse{};
        check(KSPGetOperators(smoother, &coarse, nullptr));
        check(MatGetInfo(coarse, MAT_LOCAL, &info));
        total += info.nz_used;
    }
    levels = static_cast<int>(count);
    complexity = total / fine_nnz;
}
struct ReturnPetscErrors {
    ReturnPetscErrors() { check(PetscPushErrorHandler(PetscReturnErrorHandler, nullptr)); }
    ~ReturnPetscErrors() { PetscPopErrorHandler(); }
};
mesh::Expected<Result> solve_impl(const fvm::FvGrid& grid,
                                  const fvm::ThermalResult& thermal,
                                  const Problem& p,
                                  const Observer& observe,
                                  int restart_budget = kTrueResidualRestarts,
                                  std::ostream* test_restart_diag = nullptr) {
    try {
        if (!p.preconditioner)
            return Error{"vem/solver",
                         "missing preconditioner for fem_vem.solid (X2-b): allowed pmg_colagg, "
                         "gamg, boomeramg"};
        if (*p.preconditioner != "gamg" && *p.preconditioner != "boomeramg" &&
            *p.preconditioner != "pmg_colagg")
            return Error{"vem/solver", "invalid product preconditioner"};
        if (p.cells.empty() || !p.essential || !std::isfinite(p.reference_temperature))
            return Error{"vem/input", "missing cells, constraints or reference temperature"};
        PetscBool initialized = PETSC_FALSE;
        check(PetscInitialized(&initialized));
        if (!initialized)
            return Error{"vem/solver", "PETSc must be initialized by product runtime"};
        validate_vem_options();
        std::vector<Local> local;
        std::vector<fvm::TemperaturePoint> points;
        std::vector<std::size_t> offsets{0};
        for (const auto& c : p.cells) {
            if (c.source_cv >= grid.cv_volume.size() || c.source_cv >= p.heat_capacity.size())
                return Error{"vem/input", "missing thermal CV/capacity mapping"};
            (void)elasticity(c.material);
            local.push_back(geometry(c));
            for (const auto& q : local.back().quadrature)
                points.push_back({c.source_cv, q.point, q.weight * p.heat_capacity[c.source_cv]});
            offsets.push_back(points.size());
        }
        // Preserve the absolute-temperature map for reporting. Both linear maps use
        // the same read-only quadrature points and return values in that order.
        auto mapped =
            fvm::map_temperature(grid, thermal.T_cell, thermal.T_face, p.heat_capacity, points);
        if (!mapped)
            return mapped.error();
        // Subtract at the source so a uniform reference field maps to exact zero;
        // mapping absolute temperatures first would retain reference-temperature roundoff.
        auto delta_cells = thermal.T_cell;
        auto delta_faces = thermal.T_face;
        for (auto& t : delta_cells)
            t -= p.reference_temperature;
        for (auto& t : delta_faces)
            t -= p.reference_temperature;
        auto mapped_delta =
            fvm::map_temperature(grid, delta_cells, delta_faces, p.heat_capacity, points);
        if (!mapped_delta)
            return mapped_delta.error();
        Result result;
        result.pc_requested = *p.preconditioner;
        result.temperature = std::move(mapped.value());
        result.temperature_delta = std::move(mapped_delta.value());
        result.temperature_points = std::move(points);
        std::map<Key, std::size_t> entities;
        std::vector<std::optional<double>> prescribed;
        for (std::size_t c = 0; c < local.size(); ++c) {
            auto& l = local[c];
            assemble(l,
                     p.cells[c],
                     std::span<const double>(result.temperature_delta)
                         .subspan(offsets[c], offsets[c + 1] - offsets[c]),
                     p);
            if (!std::all_of(l.stiffness.values.begin(),
                             l.stiffness.values.end(),
                             [](double x) { return std::isfinite(x); }) ||
                !std::all_of(
                    l.load.begin(), l.load.end(), [](double x) { return std::isfinite(x); }))
                return Error{"vem/solver", "nonfinite assembled stiffness or load"};
            std::vector<std::size_t> ids;
            const auto point_count = l.k2 ? 5 * p.cells[c].footprint.size() : l.nodes.size();
            for (std::size_t n = 0; n < l.nodes.size(); ++n) {
                const auto key =
                    n < point_count ? point_key(l.nodes[n]) : face_key(l.faces[n - point_count]);
                auto [it, added] = entities.emplace(key, result.nodes.size());
                ids.push_back(it->second);
                if (added) {
                    result.nodes.push_back(l.nodes[n]);
                    for (std::size_t d = 0; d < 3; ++d) {
                        auto value = p.essential(l.nodes[n], d);
                        if (n >= point_count) {
                            const auto& f = l.k2->faces[n - point_count];
                            bool any = false, all = true;
                            double integral = 0;
                            for (const auto& q : f.quadrature) {
                                auto v = p.essential(q.point, d);
                                any |= v.has_value();
                                all &= v.has_value();
                                if (v)
                                    integral += q.weight * *v;
                            }
                            if (any && !all)
                                return Error{"vem/constraints",
                                             "partial essential moment face is unsupported"};
                            value = all ? std::optional<double>(integral / f.area) : std::nullopt;
                        }
                        if (value && !std::isfinite(*value))
                            return Error{"vem/constraints", "nonfinite prescribed displacement"};
                        prescribed.push_back(value);
                    }
                }
            }
            result.cell_nodes.push_back(std::move(ids));
        }
        if (result.nodes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max() / 3))
            return Error{"vem/input", "mechanical dimension exceeds sparse index range"};
        std::map<int, vk::TraceConstraint> constraints;
        auto constrain = [&](std::size_t slave,
                             std::vector<std::size_t> masters,
                             std::vector<double> weights) {
            if (masters.size() == 1 && slave == masters.front())
                return;
            std::map<int, double> canonical;
            for (std::size_t i = 0; i < masters.size(); ++i)
                if (weights[i] != 0.0)
                    canonical[static_cast<int>(masters[i])] += weights[i];
            vk::TraceConstraint constraint{static_cast<int>(slave), {}, {}};
            for (auto [master, weight] : canonical) {
                constraint.master_nodes.push_back(master);
                constraint.weights.push_back(weight);
            }
            auto [it, added] = constraints.emplace(static_cast<int>(slave), constraint);
            if (!added) {
                if (it->second.master_nodes != constraint.master_nodes)
                    fail("conflicting shared-face trace constraints");
                for (std::size_t i = 0; i < constraint.weights.size(); ++i)
                    if (std::abs(it->second.weights[i] - constraint.weights[i]) > kTraceTolerance)
                        fail("conflicting shared-face trace weights");
            }
        };
        std::map<Key, std::vector<std::pair<std::size_t, std::size_t>>> faces;
        for (std::size_t c = 0; c < local.size(); ++c)
            for (std::size_t f = 0; f < local[c].faces.size(); ++f)
                faces[face_key(local[c].faces[f])].push_back({c, f});
        if (unsupported_overlap(local))
            return Error{"vem/trace",
                         "nonmatching/hanging shared faces require an M2 trace adapter"};
        for (const auto& [key, side] : faces) {
            (void)key;
            if (side.size() > 2)
                return Error{"vem/trace", "nonmanifold shared face"};
            if (side.size() != 2)
                continue;
            auto [a, fa] = side[0];
            auto [b, fb] = side[1];
            if (p.cells[a].kind == p.cells[b].kind)
                continue;
            if (p.cells[a].kind != Kind::Hex27) {
                std::swap(a, b);
                std::swap(fa, fb);
            }
            if (p.cells[a].kind != Kind::Hex27)
                return Error{"vem/trace", "mixed k1/k2 trace is unsupported"};
            const auto& hn = local[a].face_nodes[fa];
            const auto& vn = local[b].face_nodes[fb];
            if (local[b].faces[fb].size() != 4)
                return Error{"vem/trace", "Hex27 shared face must be quadrilateral"};
            if (p.cells[b].kind == Kind::Prism2) {
                std::vector<std::size_t> masters;
                std::vector<double> weights;
                constexpr std::array<double, 3> w{1.0 / 6, 4.0 / 6, 1.0 / 6};
                for (std::size_t j = 0; j < 3; ++j)
                    for (std::size_t i = 0; i < 3; ++i) {
                        masters.push_back(result.cell_nodes[a][hn[i + 3 * j]]);
                        weights.push_back(w[i] * w[j]);
                    }
                constrain(result.cell_nodes[b][vn.back()], std::move(masters), std::move(weights));
            } else {
                const auto& ring = local[b].faces[fb];
                Point e1{}, e2{};
                double d1 = 0, d2 = 0;
                for (std::size_t d = 0; d < 3; ++d) {
                    e1[d] = ring[1][d] - ring[0][d];
                    e2[d] = ring[3][d] - ring[0][d];
                    d1 += e1[d] * e1[d];
                    d2 += e2[d] * e2[d];
                }
                if (!(d1 > 0 && d2 > 0))
                    return Error{"vem/trace", "degenerate k1 interface"};
                std::vector<std::size_t> corners;
                for (auto n : vn)
                    corners.push_back(result.cell_nodes[b][n]);
                for (auto h : hn) {
                    auto slave = result.cell_nodes[a][h];
                    if (std::find(corners.begin(), corners.end(), slave) != corners.end())
                        continue;
                    double s = 0, t = 0;
                    for (std::size_t d = 0; d < 3; ++d) {
                        s += (local[a].nodes[h][d] - ring[0][d]) * e1[d] / d1;
                        t += (local[a].nodes[h][d] - ring[0][d]) * e2[d] / d2;
                    }
                    if (s < 0 || s > 1 || t < 0 || t > 1)
                        return Error{"vem/trace", "nonmatching k1 face coordinates"};
                    constrain(slave, corners, {(1 - s) * (1 - t), s * (1 - t), s * t, (1 - s) * t});
                }
            }
        }
        // A near-coincident point that was not keyed identically must not open
        // a crack (frozen E1). Reject rather than silently snap its coordinates.
        std::map<double, std::vector<std::size_t>> by_x;
        for (const auto& [key, id] : entities)
            if (key.front() == 0)
                by_x[result.nodes[id][0]].push_back(id);
        for (auto i = by_x.begin(); i != by_x.end(); ++i)
            for (auto j = i; j != by_x.end() && j->first - i->first <= kTraceTolerance; ++j)
                for (auto a : i->second)
                    for (auto b : j->second)
                        if (a != b && distance(result.nodes[a], result.nodes[b]) <= kTraceTolerance)
                            return Error{"vem/trace", "near-coincident unmerged interface points"};
        std::vector<vk::TraceConstraint> trace_constraints;
        for (auto& [id, c] : constraints) {
            (void)id;
            trace_constraints.push_back(std::move(c));
        }
        const auto full = static_cast<int>(3 * result.nodes.size());
        auto trace =
            vk::build_vector_trace_map(static_cast<int>(result.nodes.size()), trace_constraints);
        if (!trace)
            return trace.error();
        // Every independent node is retained in ascending full-node order.
        std::vector<std::size_t> masters;
        for (std::size_t n = 0; n < result.nodes.size(); ++n)
            if (!constraints.contains(static_cast<int>(n)))
                masters.push_back(n);
        mfem::SparseMatrix K(full, full);
        mfem::Vector F(full);
        F = 0.0;
        for (std::size_t c = 0; c < local.size(); ++c) {
            const auto& l = local[c];
            const auto& ids = result.cell_nodes[c];
            for (std::size_t i = 0; i < l.load.size(); ++i) {
                auto row = static_cast<int>(3 * ids[i / 3] + i % 3);
                F[row] += l.load[i];
                for (std::size_t j = 0; j < l.load.size(); ++j) {
                    auto v = l.stiffness(i, j);
                    if (v != 0)
                        K.Add(row, static_cast<int>(3 * ids[j / 3] + j % 3), v);
                }
            }
        }
        K.Finalize();
        std::unique_ptr<mfem::SparseMatrix> KP(mfem::Mult(K, trace.value()));
        std::unique_ptr<mfem::SparseMatrix> PT(mfem::Transpose(trace.value()));
        std::unique_ptr<mfem::SparseMatrix> A(mfem::Mult(*PT, *KP));
        mfem::Vector f(trace.value().Width());
        trace.value().MultTranspose(F, f);
        const auto dim = f.Size();
        std::vector<double> lift(static_cast<std::size_t>(dim)),
            reduced_rhs(static_cast<std::size_t>(dim));
        std::vector<int> free;
        std::vector<bool> fixed(static_cast<std::size_t>(dim));
        for (std::size_t n = 0; n < masters.size(); ++n)
            for (std::size_t d = 0; d < 3; ++d) {
                auto v = prescribed[3 * masters[n] + d];
                auto i = 3 * n + d;
                fixed[i] = v.has_value();
                if (v)
                    lift[i] = *v;
                else
                    free.push_back(static_cast<int>(i));
            }
        // Fully prescribed master components determine essential slave values.
        mfem::Vector lift_vector(lift.data(), dim), full_lift(full);
        trace.value().Mult(lift_vector, full_lift);
        for (const auto& c : trace_constraints) {
            const auto missing = masters.size();
            std::vector<std::size_t> master_indices;
            for (const auto master : c.master_nodes) {
                const auto node = static_cast<std::size_t>(master);
                const auto it = std::lower_bound(masters.begin(), masters.end(), node);
                master_indices.push_back(it != masters.end() && *it == node
                                             ? static_cast<std::size_t>(it - masters.begin())
                                             : missing);
            }
            for (std::size_t d = 0; d < 3; ++d) {
                auto v = prescribed[3 * static_cast<std::size_t>(c.slave_node) + d];
                if (!v)
                    continue;
                const auto delta = std::abs(full_lift[3 * c.slave_node + static_cast<int>(d)] - *v);
                const bool fully_mastered =
                    std::all_of(master_indices.begin(), master_indices.end(), [&](std::size_t n) {
                        return n != missing && fixed[3 * n + d];
                    });
                if (fully_mastered) {
                    result.max_slave_essential_deviation =
                        std::max(result.max_slave_essential_deviation, delta);
                    ++result.slave_essential_checked;
                    continue;
                }
                if (delta > kGeometryTolerance * (1 + std::abs(*v)))
                    return Error{"vem/constraints",
                                 "essential displacement conflicts with interface trace"};
            }
        }
        result.free_dofs = free.size();
        mfem::Vector applied(dim);
        A->Mult(lift_vector, applied);
        for (int i : free)
            reduced_rhs[static_cast<std::size_t>(i)] = f[i] - applied[i];
        result.zero_rhs =
            std::all_of(reduced_rhs.begin(), reduced_rhs.end(), [](double x) { return x == 0.0; });
        result.rhs_norm = norm(reduced_rhs);
        std::vector<double> solution(static_cast<std::size_t>(dim));
        PetscObjects petsc;
        std::string solver_diag;
        // Rank of the prescribed rigid modes is checked before KSP, even on
        // an entry-wise zero RHS. Never accept an unconstrained free body.
        std::vector<std::size_t> parent(masters.size());
        std::iota(parent.begin(), parent.end(), 0);
        auto root = [&](std::size_t i) {
            while (parent[i] != i) {
                parent[i] = parent[parent[i]];
                i = parent[i];
            }
            return i;
        };
        for (int row = 0; row < dim; ++row)
            for (int j = A->GetI()[row]; j < A->GetI()[row + 1]; ++j)
                if (A->GetData()[j] != 0.0) {
                    const auto a = root(static_cast<std::size_t>(row / 3)),
                               b = root(static_cast<std::size_t>(A->GetJ()[j] / 3));
                    if (a != b)
                        parent[b] = a;
                }
        std::map<std::size_t, std::vector<std::size_t>> components;
        for (std::size_t n = 0; n < masters.size(); ++n)
            components[root(n)].push_back(n);
        constexpr double kConstraintRankTolerance = 1e-12;
        for (const auto& [id, nodes] : components) {
            (void)id;
            Point center{};
            double scale = 0;
            for (auto n : nodes)
                for (std::size_t d = 0; d < 3; ++d)
                    center[d] += result.nodes[masters[n]][d] / static_cast<double>(nodes.size());
            for (auto n : nodes)
                scale = std::max(scale, distance(result.nodes[masters[n]], center));
            if (!(scale > 0))
                return Error{"vem/constraints", "degenerate disconnected component"};
            mfem::DenseMatrix rigid(6);
            rigid = 0.0;
            for (auto n : nodes) {
                auto x = result.nodes[masters[n]];
                for (std::size_t d = 0; d < 3; ++d)
                    x[d] = (x[d] - center[d]) / scale;
                const std::array<std::array<double, 6>, 3> modes{{{1, 0, 0, 0, x[2], -x[1]},
                                                                  {0, 1, 0, -x[2], 0, x[0]},
                                                                  {0, 0, 1, x[1], -x[0], 0}}};
                for (std::size_t d = 0; d < 3; ++d)
                    if (fixed[3 * n + d])
                        for (int i = 0; i < 6; ++i)
                            for (int j = 0; j < 6; ++j)
                                rigid(i, j) += modes[d][static_cast<std::size_t>(i)] *
                                               modes[d][static_cast<std::size_t>(j)];
            }
            for (int k = 0; k < 6; ++k) {
                if (!(rigid(k, k) > kConstraintRankTolerance))
                    return Error{"vem/constraints",
                                 "essential constraints leave a rigid mode in a component"};
                for (int i = k + 1; i < 6; ++i) {
                    const auto ratio = rigid(i, k) / rigid(k, k);
                    for (int j = k + 1; j < 6; ++j)
                        rigid(i, j) -= ratio * rigid(k, j);
                }
            }
        }
        if (!result.zero_rhs) {
            std::vector<PetscInt> row_nnz(static_cast<std::size_t>(dim));
            for (int row = 0; row < dim; ++row) {
                if (fixed[static_cast<std::size_t>(row)])
                    row_nnz[static_cast<std::size_t>(row)] = 1;
                else
                    for (int j = A->GetI()[row]; j < A->GetI()[row + 1]; ++j)
                        if (!fixed[static_cast<std::size_t>(A->GetJ()[j])])
                            ++row_nnz[static_cast<std::size_t>(row)];
            }
            check(MatCreateSeqAIJ(PETSC_COMM_SELF, dim, dim, 0, row_nnz.data(), &petsc.matrix));
            for (int row = 0; row < dim; ++row) {
                const PetscInt r = row;
                if (fixed[static_cast<std::size_t>(row)]) {
                    check(MatSetValue(petsc.matrix, r, r, 1, INSERT_VALUES));
                    continue;
                }
                for (int j = A->GetI()[row]; j < A->GetI()[row + 1]; ++j) {
                    const auto col = A->GetJ()[j];
                    if (!fixed[static_cast<std::size_t>(col)])
                        check(MatSetValue(petsc.matrix, r, col, A->GetData()[j], INSERT_VALUES));
                }
            }
            check(MatAssemblyBegin(petsc.matrix, MAT_FINAL_ASSEMBLY));
            check(MatAssemblyEnd(petsc.matrix, MAT_FINAL_ASSEMBLY));
            check(MatSetBlockSize(petsc.matrix, 3));
            const double rss_assembly = peak_rss_mib();
            // Six physical rigid-body vectors, with essential components zero.
            std::vector<Vec> modes;
            struct ModeGuard {
                std::vector<Vec>& v;
                ~ModeGuard() {
                    for (auto& x : v)
                        VecDestroy(&x);
                }
            } mode_guard{modes};
            for (std::size_t m = 0; m < 6; ++m) {
                Vec v{};
                check(VecCreateSeq(PETSC_COMM_SELF, dim, &v));
                modes.push_back(v);
                for (std::size_t n = 0; n < masters.size(); ++n) {
                    auto x = result.nodes[masters[n]];
                    const std::array<Point, 6> values{{{1, 0, 0},
                                                       {0, 1, 0},
                                                       {0, 0, 1},
                                                       {0, -x[2], x[1]},
                                                       {x[2], 0, -x[0]},
                                                       {-x[1], x[0], 0}}};
                    for (std::size_t d = 0; d < 3; ++d)
                        check(VecSetValue(v,
                                          static_cast<PetscInt>(3 * n + d),
                                          fixed[3 * n + d] ? 0 : values[m][d],
                                          INSERT_VALUES));
                }
                check(VecAssemblyBegin(v));
                check(VecAssemblyEnd(v));
                for (std::size_t j = 0; j + 1 < modes.size(); ++j) {
                    PetscScalar dot{};
                    check(VecDot(modes[j], v, &dot));
                    check(VecAXPY(v, -dot, modes[j]));
                }
                PetscReal length{};
                check(VecNorm(v, NORM_2, &length));
                if (length > kTraceTolerance)
                    check(VecScale(v, 1 / length));
                else {
                    check(VecDestroy(&modes.back()));
                    modes.pop_back();
                }
            }
            if (!modes.empty()) {
                check(MatNullSpaceCreate(PETSC_COMM_SELF,
                                         PETSC_FALSE,
                                         static_cast<PetscInt>(modes.size()),
                                         modes.data(),
                                         &petsc.modes));
                check(MatSetNearNullSpace(petsc.matrix, petsc.modes));
            }
            check(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, dim, reduced_rhs.data(), &petsc.rhs));
            check(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, dim, solution.data(), &petsc.solution));
            if (observe)
                observe(true, petsc.matrix, petsc.rhs, petsc.solution, nullptr);
            check(KSPCreate(PETSC_COMM_SELF, &petsc.ksp));
            int levels = 0;
            double complexity = std::numeric_limits<double>::quiet_NaN();
            double setup_s{}, solve_s{}, rss_setup{}, rss_solve{};
            PetscErrorCode setup_error{}, solve_error{};
            KSPConvergedReason reason{};
            PetscInt continued_iterations = -1; // #583: total over bounded restarts, if any
            int true_restarts = 0; // D3-RED: diagnostic copy of the restart count
            // D3-RED diagnostics only: effective rtol and the true residual ratio of the
            // first solve, before any true-residual restart.
            double rtol_diag = std::numeric_limits<double>::quiet_NaN();
            double true_first_diag = std::numeric_limits<double>::quiet_NaN();
            PetscReal ksp_residual{}, true_residual{};
            std::optional<vk::ColgmgHighArRecord> colagg;
            std::string column_diag;
            if (*p.preconditioner == "pmg_colagg") {
                try {
                    ReturnPetscErrors errors;
                    vk::ColgmgHighArInput input;
                    input.A = petsc.matrix;
                    // Master order is the AIJ's 3*n+d order. Assign contiguous
                    // column IDs in this deterministic order, comparing to the
                    // representative with exactly the component's x/y tolerance.
                    std::map<std::array<double, 2>, int> columns;
                    for (auto master : masters) {
                        const auto& x = result.nodes[master];
                        input.x.push_back(x[0]);
                        input.y.push_back(x[1]);
                        input.z.push_back(x[2]);
                        const double window = 2e-12 * std::max(1.0, std::abs(x[0]));
                        auto candidate = columns.lower_bound(
                            {x[0] - window, -std::numeric_limits<double>::infinity()});
                        int id = -1;
                        for (; candidate != columns.end() && candidate->first[0] <= x[0] + window;
                             ++candidate) {
                            const auto& xy = candidate->first;
                            if (std::abs(x[0] - xy[0]) <= 1e-12 * std::max(1.0, std::abs(xy[0])) &&
                                std::abs(x[1] - xy[1]) <= 1e-12 * std::max(1.0, std::abs(xy[1]))) {
                                id = candidate->second;
                                break;
                            }
                        }
                        if (id < 0) {
                            id = static_cast<int>(columns.size());
                            columns.emplace(std::array{x[0], x[1]}, id);
                        }
                        input.column_id.push_back(id);
                    }
                    for (int row = 0; row < dim; ++row)
                        if (fixed[static_cast<std::size_t>(row)])
                            input.essential_dofs.push_back(static_cast<PetscInt>(row));
                    check(PetscOptionsCreate(&petsc.ksp_options));
                    copy_diagnostic_options(petsc.ksp_options);
                    check(PetscObjectSetOptions(reinterpret_cast<PetscObject>(petsc.ksp),
                                                petsc.ksp_options));
                    check(KSPSetOptionsPrefix(petsc.ksp, "vem_"));
                    check(KSPSetType(petsc.ksp, KSPCG));
                    check(KSPSetSkipPCSetFromOptions(petsc.ksp, PETSC_TRUE));
                    check(KSPSetFromOptions(petsc.ksp));
                    // Contract (colgmg_highar.cpp:303-305): leave two-level PCMG on this KSP.
                    colagg = vk::solve_colgmg_highar(petsc.ksp, petsc.rhs, petsc.solution, input);
                    if (observe)
                        observe(false, petsc.matrix, petsc.rhs, petsc.solution, petsc.ksp);
                    PC pc{};
                    const char* actual{};
                    PetscInt actual_levels{};
                    check(KSPGetPC(petsc.ksp, &pc));
                    check(PCGetType(pc, &actual));
                    const bool is_mg = actual && std::string(actual) == PCMG;
                    if (is_mg)
                        check(PCMGGetLevels(pc, &actual_levels));
                    if (!is_mg || actual_levels != 2)
                        return Error{"vem/solver", "pmg_colagg: live PC is not 2-level PCMG"};
                    reason = static_cast<KSPConvergedReason>(colagg->ksp_reason);
                    result.reason = colagg->ksp_reason;
                    result.iterations = static_cast<int>(colagg->iterations);
                    result.pc_used = "pmg_colagg";
                    levels = static_cast<int>(actual_levels);
                    MatInfo info{};
                    check(MatGetInfo(petsc.matrix, MAT_LOCAL, &info));
                    complexity =
                        (info.nz_used + static_cast<double>(colagg->coarse_nnz)) / info.nz_used;
                    PetscReal bnorm{};
                    check(VecNorm(petsc.rhs, NORM_2, &bnorm));
                    ksp_residual = colagg->true_rel_residual * bnorm;
                    setup_s = colagg->setup_seconds;
                    solve_s = colagg->solve_seconds;
                    // The component reports only its final high-water mark;
                    // a separate setup-stage RSS is not observed by this API.
                    rss_setup = std::numeric_limits<double>::quiet_NaN();
                    rss_solve = colagg->peak_rss_mib;
                } catch (const vk::ColgmgHighArUnsupported& e) {
                    return Error{"vem/solver", std::string("pmg_colagg unsupported: ") + e.what()};
                } catch (const std::exception& e) {
                    return Error{"vem/solver", std::string("pmg_colagg failed: ") + e.what()};
                }
            } else {
                check(PetscOptionsCreate(&petsc.ksp_options));
                copy_diagnostic_options(petsc.ksp_options);
                check(PetscObjectSetOptions(reinterpret_cast<PetscObject>(petsc.ksp),
                                            petsc.ksp_options));
                check(KSPSetOptionsPrefix(petsc.ksp, "vem_"));
                check(KSPSetType(petsc.ksp, KSPCG));
                check(KSPSetOperators(petsc.ksp, petsc.matrix, petsc.matrix));
                PC pc{};
                check(KSPGetPC(petsc.ksp, &pc));
                check(PetscOptionsCreate(&petsc.options));
                check(PetscObjectSetOptions(reinterpret_cast<PetscObject>(pc), petsc.options));
                if (*p.preconditioner == "gamg") {
                    check(PCSetType(pc, PCGAMG));
                    check(PCGAMGSetGraphSymmetrize(pc, PETSC_TRUE));
                } else {
                    check(PCSetType(pc, PCHYPRE));
                    check(PCHYPRESetType(pc, "boomeramg"));
                    // PETSc PCHYPRE documentation: BoomerAMG consumes the supplied
                    // rigid modes only with BOTH nodal coarsening and vector
                    // interpolation enabled. A private options database prevents
                    // any ambient options from changing the explicit product PC.
                    check(PetscOptionsSetValue(
                        petsc.options, "-vem_pc_hypre_boomeramg_nodal_coarsen", "6"));
                    check(PetscOptionsSetValue(
                        petsc.options, "-vem_pc_hypre_boomeramg_vec_interp_variant", "3"));
                    check(PCSetFromOptions(pc));
                }
                const double rtol_eff = p.rtol.value_or(kRtol);
                const int max_iter_eff = p.max_iter.value_or(kMaxIterations);
                rtol_diag = rtol_eff;
                if (!std::isfinite(rtol_eff) || rtol_eff <= 0)
                    return Error{"vem/input", "rtol must be finite and positive"};
                if (max_iter_eff < 1)
                    return Error{"vem/input", "max_iter must be positive"};
                check(KSPSetTolerances(petsc.ksp, rtol_eff, 0, PETSC_DEFAULT, max_iter_eff));
                // Preserve the explicit PC configuration and its original parsing
                // order; only the KSP's approved observational options are parsed.
                check(KSPSetSkipPCSetFromOptions(petsc.ksp, PETSC_TRUE));
                check(KSPSetFromOptions(petsc.ksp));
                {
                    ReturnPetscErrors errors;
                    auto start = Clock::now();
                    setup_error = KSPSetUp(petsc.ksp);
                    setup_s = elapsed(start);
                    rss_setup = peak_rss_mib();
                    KSPConvergedReason setup_reason{};
                    check(KSPGetConvergedReason(petsc.ksp, &setup_reason));
                    // PETSc can report PC failure through the KSP reason while
                    // returning success from KSPSetUp. Keep 0/nan in that case too.
                    const internal::column::Context* columns{};
                    if (!setup_error && setup_reason >= 0 && *p.preconditioner == "gamg") {
                        try {
                            gamg_hierarchy(pc, petsc.matrix, levels, complexity);
                            auto partition = levels > 1
                                                 ? internal::build_columns(
                                                       petsc.matrix, p, result, masters, components)
                                                 : internal::column::skip("single_level");
                            if (partition.inapplicable)
                                column_diag = std::string(" column_pc=") + partition.inapplicable;
                            else {
                                auto configured = internal::configure_finest_column_pc(
                                    pc, std::move(partition), &columns);
                                if (!configured)
                                    fail(configured.error().reason);
                                if (!configured.value())
                                    fail("GAMG lost its finest smoother");
                                column_diag = columns->summary(petsc.matrix);
                            }
                        } catch (const std::exception& e) {
                            setup_error = PETSC_ERR_LIB;
                            column_diag = std::string(" column_setup_error=") + e.what();
                        }
                        setup_s = elapsed(start);
                        rss_setup = peak_rss_mib();
                    }
                    if (!setup_error && setup_reason >= 0) {
                        if (*p.preconditioner != "gamg") {
                            levels = -1;
                            complexity = -1;
                        }
                        start = Clock::now();
                        solve_error = KSPSolve(petsc.ksp, petsc.rhs, petsc.solution);
                        // #583: the first solve is unchanged (norm type, zero guess, PC side,
                        // rtol, max_it). Only if it converged but the true residual
                        // ||b-Ax||/||b|| misses the same rtol, continue with the existing
                        // bounded restart pattern (colgmg_highar.cpp:474-489): nonzero guess,
                        // at most kTrueResidualRestarts, total iterations <= max_it. The KSP
                        // configuration is restored afterwards. Not kResidualDoor/R5.
                        if (!solve_error && result.rhs_norm > 0) {
                            KSPConvergedReason segment{};
                            PetscInt used{};
                            check(KSPGetConvergedReason(petsc.ksp, &segment));
                            check(KSPGetIterationNumber(petsc.ksp, &used));
                            PetscInt total = used;
                            Vec r{};
                            check(VecDuplicate(petsc.rhs, &r));
                            auto true_ratio = [&] {
                                PetscReal n{};
                                check(MatMult(petsc.matrix, petsc.solution, r));
                                check(VecAYPX(r, -1, petsc.rhs));
                                check(VecNorm(r, NORM_2, &n));
                                return static_cast<double>(n) / result.rhs_norm;
                            };
                            KSPNormType original_norm{};
                            PetscReal original_rtol{}, original_atol{}, original_dtol{};
                            PetscInt original_max_it{};
                            PetscBool original_guess{};
                            auto record_segment = [&](int index) {
                                if (test_restart_diag)
                                    *test_restart_diag
                                        << std::setprecision(17) << "RESTART_DIAG segment=" << index
                                        << " used=" << used << " true_ratio=" << true_ratio()
                                        << "\n";
                            };
                            record_segment(0);
                            true_first_diag = true_ratio();
                            int restarts = 0;
                            while (segment > 0 && restarts < restart_budget &&
                                   total < max_iter_eff && true_ratio() > rtol_eff) {
                                if (!restarts) {
                                    check(KSPGetNormType(petsc.ksp, &original_norm));
                                    check(KSPGetTolerances(petsc.ksp,
                                                           &original_rtol,
                                                           &original_atol,
                                                           &original_dtol,
                                                           &original_max_it));
                                    check(KSPGetInitialGuessNonzero(petsc.ksp, &original_guess));
                                }
                                ++restarts;
                                check(KSPSetNormType(petsc.ksp, KSP_NORM_UNPRECONDITIONED));
                                check(KSPSetTolerances(
                                    petsc.ksp, rtol_eff, 0, PETSC_DEFAULT, max_iter_eff - total));
                                check(KSPSetInitialGuessNonzero(petsc.ksp, PETSC_TRUE));
                                solve_error = KSPSolve(petsc.ksp, petsc.rhs, petsc.solution);
                                if (solve_error)
                                    break;
                                check(KSPGetConvergedReason(petsc.ksp, &segment));
                                check(KSPGetIterationNumber(petsc.ksp, &used));
                                total += used;
                                record_segment(restarts);
                            }
                            if (test_restart_diag)
                                *test_restart_diag << "RESTART_DIAG budget=" << restart_budget
                                                   << " restarts=" << restarts
                                                   << " iterations=" << total << "\n";
                            check(VecDestroy(&r));
                            if (restarts) {
                                check(KSPSetTolerances(petsc.ksp,
                                                       original_rtol,
                                                       original_atol,
                                                       original_dtol,
                                                       original_max_it));
                                check(KSPSetNormType(petsc.ksp, original_norm));
                                check(KSPSetInitialGuessNonzero(petsc.ksp, original_guess));
                                continued_iterations = total;
                            }
                            true_restarts = restarts;
                        }
                        solve_s = elapsed(start);
                        if (columns && columns->failure) {
                            if (!solve_error)
                                solve_error = PETSC_ERR_LIB;
                            try {
                                std::rethrow_exception(columns->failure);
                            } catch (const std::exception& e) {
                                column_diag += std::string(" column_apply_error=") + e.what();
                            }
                        }
                    }
                    rss_solve = peak_rss_mib();
                }
                check(KSPGetConvergedReason(petsc.ksp, &reason));
                if ((setup_error || solve_error) && reason >= 0)
                    reason = KSP_DIVERGED_PC_FAILED;
                result.reason = static_cast<int>(reason);
                PetscInt iterations{};
                check(KSPGetIterationNumber(petsc.ksp, &iterations));
                result.iterations =
                    static_cast<int>(continued_iterations >= 0 ? continued_iterations : iterations);
                const char* actual{};
                check(PCGetType(pc, &actual));
                result.pc_used = actual ? actual : "";
                if (result.pc_used == "hypre") {
                    const char* subtype{};
                    check(PCHYPREGetType(pc, &subtype));
                    result.pc_used = subtype ? subtype : "";
                }
                check(KSPGetResidualNorm(petsc.ksp, &ksp_residual));
            }
            check(VecDuplicate(petsc.rhs, &petsc.residual));
            check(MatMult(petsc.matrix, petsc.solution, petsc.residual));
            check(VecAXPY(petsc.residual, -1, petsc.rhs));
            check(VecNorm(petsc.residual, NORM_2, &true_residual));
            solver_diag = internal::format_solver_diag(result.reason,
                                                       result.iterations,
                                                       ksp_residual,
                                                       true_residual,
                                                       result.pc_used,
                                                       levels,
                                                       complexity,
                                                       setup_s,
                                                       solve_s,
                                                       rss_assembly,
                                                       rss_setup,
                                                       rss_solve,
                                                       result.rhs_norm);
            solver_diag += column_diag;
            // D3-RED diagnostic only: true-residual restarts taken after the first solve
            // (0 = first solve already met rtol). Does not alter any solver decision.
            if (!colagg) {
                std::ostringstream extra;
                extra.imbue(std::locale::classic());
                extra << std::setprecision(std::numeric_limits<double>::max_digits10)
                      << " true_restarts=" << true_restarts << " rtol_eff=" << rtol_diag
                      << " true_residual_first=" << true_first_diag;
                solver_diag += extra.str();
            }
            if (colagg) {
                std::ostringstream extra;
                extra.imbue(std::locale::classic());
                extra << std::setprecision(std::numeric_limits<double>::max_digits10)
                      << " variant=colgmg_highar restarts=" << colagg->restarts
                      << " comp_true_rel_residual=" << colagg->true_rel_residual
                      << " peak_rss_mib=" << colagg->peak_rss_mib
                      << " coarse_n=" << colagg->coarse_n << " coarse_nnz=" << colagg->coarse_nnz
                      << " coarse_factor_nnz=" << colagg->coarse_factor_nnz
                      << " coarse_factor_s=" << colagg->coarse_factor_seconds;
                solver_diag += extra.str();
            }
            if (observe && !colagg)
                observe(false, petsc.matrix, petsc.rhs, petsc.solution, petsc.ksp);
            if (setup_error || solve_error || reason <= 0 || result.pc_used != *p.preconditioner ||
                (colagg && !colagg->converged))
                return Error{"vem/solver", solver_diag};
        } else
            result.pc_used = "none";
        mfem::Vector ur(solution.data(), dim);
        A->Mult(ur, applied);
        std::vector<double> residual;
        for (auto i : free)
            residual.push_back(applied[i] - reduced_rhs[static_cast<std::size_t>(i)]);
        result.residual_norm = norm(residual);
        if (!std::isfinite(result.residual_norm) || !std::isfinite(result.rhs_norm) ||
            !(result.residual_norm <= kResidualDoor * result.rhs_norm))
            return Error{"vem/solver", "true residual failed multiplicative R5 gate"};
        if (!result.zero_rhs) {
            const auto fields = solver_diag.find(" reason=");
            std::clog << "vem/solver: diag" << solver_diag.substr(fields) << '\n';
        }
        for (int i = 0; i < dim; ++i)
            solution[static_cast<std::size_t>(i)] += lift[static_cast<std::size_t>(i)];
        result.displacement.resize(static_cast<std::size_t>(full));
        mfem::Vector ufull(result.displacement.data(), full);
        trace.value().Mult(ur, ufull);
        return result;
    } catch (const std::exception& e) {
        return Error{"vem/solver", e.what()};
    }
}
} // namespace
#if !defined(CHIPCAE_FEM_TEST_HOOKS)
mesh::Expected<Result>
solve(const fvm::FvGrid& grid, const fvm::ThermalResult& thermal, const Problem& p) {
    return solve_impl(grid, thermal, p, {});
}
#endif
namespace internal {
#if !defined(CHIPCAE_FEM_TEST_HOOKS)
mesh::Expected<Result> solve_observed(const fvm::FvGrid& grid,
                                      const fvm::ThermalResult& thermal,
                                      const Problem& p,
                                      const Observer& observe) {
    return solve_impl(grid, thermal, p, observe);
}
#endif
#if defined(CHIPCAE_FEM_TEST_HOOKS)
// Test-only entry: the public solve and solve_observed retain the default budget.
mesh::Expected<Result> solve_with_restart_budget(const fvm::FvGrid& grid,
                                                 const fvm::ThermalResult& thermal,
                                                 const Problem& p,
                                                 int budget,
                                                 std::ostream* diagnostics) {
    return solve_impl(grid, thermal, p, {}, budget, diagnostics);
}
#else
mesh::Expected<std::vector<K2ProjectedGradient>> k2_projected_gradients(const Problem& p,
                                                                        const Result& r) {
    try {
        if (r.cell_nodes.size() != p.cells.size())
            return Error{"vem/k2/accessor", "result does not match the problem cells"};
        // Recovery needs the process-local mapped rise retained by solve(); absolute
        // temperatures alone cannot reconstruct the same thermal load.
        if (r.temperature_delta.size() != r.temperature.size())
            return Error{"vem/k2/accessor", "temperature rise size mismatch"};
        std::vector<K2ProjectedGradient> out;
        std::size_t offset = 0;
        for (std::size_t c = 0; c < p.cells.size(); ++c) {
            const auto& cell = p.cells[c];
            if (cell.kind != Kind::Prism2)
                return Error{"vem/k2/accessor", "projected gradients exist for Prism2 cells only"};
            auto l = geometry(cell);
            const auto& e = *l.k2;
            const auto nq = l.quadrature.size();
            if (offset + nq > r.temperature.size() || r.cell_nodes[c].size() != e.boundary_dofs)
                return Error{"vem/k2/accessor", "temperature or DOF map size mismatch"};
            // Full element load (body + thermal), exactly as in assemble().
            const auto full_dim = 3 * (e.boundary_dofs + 1);
            std::vector<double> f(full_dim, 0);
            const double beta =
                cell.material.young * cell.material.alpha / (1 - 2 * cell.material.poisson);
            const auto stress =
                cell.material.C ? thermal_stress(elasticity(cell.material), cell.material.alpha3)
                                : std::array<double, 6>{};
            for (std::size_t q = 0; q < nq; ++q) {
                const auto& qp = l.quadrature[q];
                std::array<double, 4> monomial{1, 0, 0, 0};
                for (std::size_t a = 0; a < 3; ++a)
                    monomial[a + 1] = (qp.point[a] - e.center[a]) / e.scale;
                for (std::size_t i = 0; i < full_dim; ++i) {
                    Point grad{};
                    for (std::size_t a = 0; a < 3; ++a)
                        for (std::size_t m = 0; m < 4; ++m)
                            grad[a] += e.gradient_projection[a](m, i / 3) * monomial[m];
                    const auto B = strain(grad, i % 3);
                    if (cell.material.C) {
                        double value = 0;
                        for (std::size_t a = 0; a < 6; ++a)
                            value += B[a] * stress[a];
                        f[i] += qp.weight * value * r.temperature_delta[offset + q];
                    } else {
                        f[i] += qp.weight * beta * r.temperature_delta[offset + q] *
                                (B[0] + B[1] + B[2]);
                    }
                }
            }
            offset += nq;
            if (p.body) {
                auto body = vk::prism_k2_body_load(e, p.body);
                if (!body)
                    return body.error();
                for (std::size_t i = 0; i < full_dim; ++i)
                    f[i] += body.value()[i];
            }
            std::vector<double> boundary(3 * e.boundary_dofs);
            for (std::size_t j = 0; j < e.boundary_dofs; ++j)
                for (std::size_t d = 0; d < 3; ++d)
                    boundary[3 * j + d] = r.displacement[3 * r.cell_nodes[c][j] + d];
            auto mean = vk::prism_k2_recover_mean(e, boundary, f);
            if (!mean)
                return mean.error();
            K2ProjectedGradient g;
            g.center = e.center;
            g.scale = e.scale;
            g.mean = mean.value();
            for (std::size_t j = 0; j <= e.boundary_dofs; ++j)
                for (std::size_t comp = 0; comp < 3; ++comp) {
                    const double u = j < e.boundary_dofs ? boundary[3 * j + comp] : g.mean[comp];
                    for (std::size_t a = 0; a < 3; ++a)
                        for (std::size_t m = 0; m < 4; ++m)
                            g.grad[comp][a][m] += e.gradient_projection[a](m, j) * u;
                }
            out.push_back(g);
        }
        if (offset != r.temperature.size())
            return Error{"vem/k2/accessor", "temperature quadrature count mismatch"};
        return out;
    } catch (const std::exception& error) {
        return Error{"vem/k2/accessor", error.what()};
    }
}
#endif
} // namespace internal
} // namespace chipcae::solvers::fem::product
