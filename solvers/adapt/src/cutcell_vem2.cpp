#include "chipcae/adapt/cutcell/amg.hpp"
#include "chipcae/adapt/cutcell/direct.hpp"
#include "chipcae/adapt/cutcell/vem2.hpp"
#include "cutcell_fine_operator.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <numeric>
#include <set>
#include <stdexcept>

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell::k2 {
namespace {
// Enhanced spaces and computable H1 projectors: Beirao da Veiga, Dassi,
// Russo (2017), arXiv:1703.02882, sections 2.3-2.5. Original implementation.
constexpr std::array<std::array<unsigned, 3>, 10> powers{{{0, 0, 0},
                                                          {1, 0, 0},
                                                          {0, 1, 0},
                                                          {0, 0, 1},
                                                          {2, 0, 0},
                                                          {0, 2, 0},
                                                          {0, 0, 2},
                                                          {1, 1, 0},
                                                          {0, 1, 1},
                                                          {1, 0, 1}}};
constexpr std::size_t absent = std::numeric_limits<std::size_t>::max();
struct Sample {
    Vec3 x;
    double weight;
};
using Rule = std::vector<Sample>;
// Five-point Gauss on [0,1]. Duffy Jacobians add at most degree two;
// the resulting triangle/tetrahedron rules are exact through degree seven.
constexpr std::array<double, 5> abscissa{
    .0469100770306680036, .2307653449471584545, .5, .7692346550528415455, .9530899229693319964};
constexpr std::array<double, 5> weights{.1184634425280945438,
                                        .2393143352496832340,
                                        .2844444444444444444,
                                        .2393143352496832340,
                                        .1184634425280945438};
Rule face_rule(const Mesh& mesh, const Face& face) {
    Rule rule;
    const auto& a = mesh.vertices[face.vertices.front()];
    for (std::size_t j = 1; j + 1 < face.vertices.size(); ++j) {
        const auto b = mesh.vertices[face.vertices[j]] - a;
        const auto c = mesh.vertices[face.vertices[j + 1]] - a;
        const double jac = dot(cross(b, c), face.normal);
        for (std::size_t r = 0; r < 5; ++r)
            for (std::size_t s = 0; s < 5; ++s)
                rule.push_back(
                    {a + b * (abscissa[r] * (1 - abscissa[s])) + c * (abscissa[r] * abscissa[s]),
                     jac * abscissa[r] * weights[r] * weights[s]});
    }
    return rule;
}
Rule cell_rule(const Mesh& mesh, std::size_t cell) {
    Rule rule;
    for (auto id : mesh.cells[cell].pieces) {
        const auto& piece = mesh.pieces[id];
        const auto& o = piece.centroid;
        for (const auto& face : piece.polygons)
            for (std::size_t j = 1; j + 1 < face.size(); ++j) {
                const auto a = mesh.vertices[face[0]] - o, b = mesh.vertices[face[j]] - o,
                           c = mesh.vertices[face[j + 1]] - o;
                const double jac = dot(a, cross(b, c));
                for (std::size_t r = 0; r < 5; ++r)
                    for (std::size_t s = 0; s < 5; ++s)
                        for (std::size_t t = 0; t < 5; ++t) {
                            const double x = abscissa[r], y = abscissa[s], z = abscissa[t];
                            rule.push_back(
                                {o + a * (x * (1 - y)) + b * (x * y * (1 - z)) + c * (x * y * z),
                                 jac * x * x * y * weights[r] * weights[s] * weights[t]});
                        }
            }
    }
    return rule;
}
double integrate(const Rule& rule, const std::function<double(const Vec3&)>& f) {
    long double sum = 0;
    for (const auto& s : rule)
        sum += static_cast<long double>(s.weight) * f(s.x);
    return static_cast<double>(sum);
}
struct Frame {
    Vec3 origin{};
    std::array<Vec3, 3> axes{};
    std::vector<std::size_t> monomials{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
};
double power(double x, unsigned p) {
    return p == 0 ? 1 : p == 1 ? x : x * x;
}
struct Basis {
    std::vector<double> value;
    std::vector<Vec3> gradient;
};
Basis basis(const Frame& f, const Vec3& x) {
    Vec3 y{};
    for (std::size_t d = 0; d < 3; ++d)
        y[d] = dot(x - f.origin, f.axes[d]);
    Basis out;
    for (auto id : f.monomials) {
        const auto& p = powers[id];
        out.value.push_back(power(y[0], p[0]) * power(y[1], p[1]) * power(y[2], p[2]));
        Vec3 gradient{};
        for (std::size_t d = 0; d < 3; ++d) {
            if (p[d] == 0)
                continue;
            double coefficient = static_cast<double>(p[d]);
            for (std::size_t k = 0; k < 3; ++k)
                coefficient *= power(y[k], p[k] - (k == d ? 1U : 0U));
            gradient = gradient + f.axes[d] * coefficient;
        }
        out.gradient.push_back(gradient);
    }
    return out;
}
std::array<Vec3, 3> hessian(const Frame& f, std::size_t i) {
    const auto& p = powers[f.monomials[i]];
    std::array<Vec3, 3> h{};
    for (std::size_t a = 0; a < 3; ++a)
        for (std::size_t b = 0; b < 3; ++b) {
            if (p[a] == 0 || p[b] < (a == b ? 2U : 1U))
                continue;
            const double factor = static_cast<double>(p[a] * (p[b] - (a == b ? 1U : 0U)));
            for (std::size_t r = 0; r < 3; ++r)
                for (std::size_t c = 0; c < 3; ++c)
                    h[r][c] += factor * f.axes[a][r] * f.axes[b][c];
        }
    return h;
}
double laplacian(const Frame& f, std::size_t i) {
    const auto h = hessian(f, i);
    return h[0][0] + h[1][1] + h[2][2];
}
Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix c(a.rows, b.cols);
    for (std::size_t i = 0; i < a.rows; ++i)
        for (std::size_t j = 0; j < b.cols; ++j) {
            long double sum = 0;
            for (std::size_t k = 0; k < a.cols; ++k)
                sum += static_cast<long double>(a(i, k)) * b(k, j);
            c(i, j) = static_cast<double>(sum);
        }
    return c;
}
// Equilibrated, column-pivoted twice-orthogonalised QR. Local saddle/mean
// systems only; the existing 1e-13 rank guard is retained.
Matrix solve_dense(Matrix a, Matrix b) {
    const auto n = a.rows;
    using Extended = std::vector<long double>;
    std::vector<Extended> columns(n, Extended(n));
    std::vector<long double> scales(n), r(n * n), qt(n * b.cols);
    std::vector<std::size_t> permutation(n);
    std::iota(permutation.begin(), permutation.end(), 0);
    for (std::size_t i = 0; i < n; ++i) {
        double scale = 0;
        for (std::size_t j = 0; j < n; ++j)
            scale = std::max(scale, std::abs(a(i, j)));
        if (!(scale > 0))
            throw std::runtime_error("singular quadratic projector row");
        for (std::size_t j = 0; j < n; ++j)
            columns[j][i] = static_cast<long double>(a(i, j)) / scale;
        for (std::size_t j = 0; j < b.cols; ++j)
            b(i, j) /= scale;
    }
    const auto inner = [](const Extended& x, const Extended& y) {
        return std::inner_product(x.begin(), x.end(), y.begin(), 0.L);
    };
    for (std::size_t j = 0; j < n; ++j) {
        scales[j] = std::sqrt(inner(columns[j], columns[j]));
        if (!(scales[j] > 0))
            throw std::runtime_error("rank-deficient quadratic projector");
        for (auto& x : columns[j])
            x /= scales[j];
    }
    for (std::size_t k = 0; k < n; ++k) {
        std::size_t pivot = k;
        for (std::size_t j = k + 1; j < n; ++j)
            if (inner(columns[j], columns[j]) > inner(columns[pivot], columns[pivot]))
                pivot = j;
        std::swap(columns[k], columns[pivot]);
        std::swap(permutation[k], permutation[pivot]);
        for (std::size_t i = 0; i < k; ++i)
            std::swap(r[i * n + k], r[i * n + pivot]);
        const auto length = std::sqrt(inner(columns[k], columns[k]));
        if (!(length > 1e-13L))
            throw std::runtime_error("rank-deficient quadratic projector");
        r[k * n + k] = length;
        for (auto& x : columns[k])
            x /= length;
        for (std::size_t j = 0; j < b.cols; ++j)
            for (std::size_t i = 0; i < n; ++i)
                qt[k * b.cols + j] += columns[k][i] * b(i, j);
        for (std::size_t j = k + 1; j < n; ++j)
            for (unsigned pass = 0; pass < 2; ++pass) {
                const auto coefficient = inner(columns[k], columns[j]);
                r[k * n + j] += coefficient;
                for (std::size_t i = 0; i < n; ++i)
                    columns[j][i] -= coefficient * columns[k][i];
            }
    }
    Matrix out(n, b.cols);
    for (std::size_t j = 0; j < b.cols; ++j) {
        Extended x(n);
        for (std::size_t i = n; i-- > 0;) {
            auto value = qt[i * b.cols + j];
            for (std::size_t k = i + 1; k < n; ++k)
                value -= r[i * n + k] * x[k];
            x[i] = value / r[i * n + i];
            out(permutation[i], j) = static_cast<double>(x[i] / scales[permutation[i]]);
        }
    }
    return out;
}
// The constant is fixed by the cell/face mean. Cholesky of the diagonally
// scaled positive H1 block is an implicit H1-orthonormal polynomial basis;
// coefficients are transformed back to the existing scaled monomials.
Matrix solve_mean(const Matrix& a, const Matrix& b) {
    const auto n = a.rows;
    std::vector<long double> scale(n), l(n * n);
    for (std::size_t i = 1; i < n; ++i) {
        if (!(a(i, i) > 0))
            throw std::runtime_error("nonpositive quadratic H1 block");
        scale[i] = std::sqrt(static_cast<long double>(a(i, i)));
        for (std::size_t j = 1; j <= i; ++j) {
            long double value = static_cast<long double>(a(i, j)) / (scale[i] * scale[j]);
            for (std::size_t k = 1; k < j; ++k)
                value -= l[i * n + k] * l[j * n + k];
            if (i == j) {
                if (!(value > 1e-13L))
                    throw std::runtime_error("rank-deficient quadratic H1 block");
                l[i * n + j] = std::sqrt(value);
            } else
                l[i * n + j] = value / l[j * n + j];
        }
    }
    Matrix out(n, b.cols);
    for (std::size_t j = 0; j < b.cols; ++j) {
        std::vector<long double> x(n);
        for (std::size_t i = 1; i < n; ++i) {
            long double value = static_cast<long double>(b(i, j)) / scale[i];
            for (std::size_t k = 1; k < i; ++k)
                value -= l[i * n + k] * x[k];
            x[i] = value / l[i * n + i];
        }
        for (std::size_t i = n; i-- > 1;) {
            auto value = x[i];
            for (std::size_t k = i + 1; k < n; ++k)
                value -= l[k * n + i] * x[k];
            x[i] = value / l[i * n + i];
            out(i, j) = static_cast<double>(x[i] / scale[i]);
        }
        long double mean = b(0, j);
        for (std::size_t i = 1; i < n; ++i)
            mean -= static_cast<long double>(a(0, i)) * out(i, j);
        out(0, j) = static_cast<double>(mean / a(0, 0));
    }
    return out;
}
// Pi D = I is an exact algebraic identity. Re-express the numerically computed
// range in the original polynomial coordinates; this near-identity solve
// removes amplified integration/solve roundoff, not a physical effectivity fit.
Matrix reproduce(Matrix pi, const Matrix& dofs, double consistency_guard = 2e-9) {
    const auto identity = multiply(pi, dofs);
    double defect = 0;
    for (std::size_t i = 0; i < identity.rows; ++i)
        for (std::size_t j = 0; j < identity.cols; ++j)
            defect = std::max(defect, std::abs(identity(i, j) - (i == j ? 1. : 0.)));
    // Preserve the original local consistency guard BEFORE the roundoff repair.
    if (!(defect <= consistency_guard))
        throw std::runtime_error(
            "quadratic polynomial projector is inconsistent before refinement");
    if (std::getenv("CHIPCAE_CUTCELL_PROJECTOR_TRACE"))
        std::cout << "projector rows=" << pi.rows << " raw_reproduction=" << defect << std::endl;
    return solve_dense(identity, std::move(pi));
}
struct Local {
    Frame frame;
    std::vector<std::size_t> ids;
    Matrix pi, dof_polynomial, gram;
};
Local face_projection(const Mesh& mesh, const Face& face, const std::vector<std::size_t>& ids) {
    Local out;
    out.ids = ids;
    const auto n = face.vertices.size(), nd = ids.size();
    const Vec3 tangent = mesh.vertices[face.vertices[1]] - mesh.vertices[face.vertices[0]];
    double h = 0;
    for (auto v : face.vertices)
        h = std::max(h, norm(mesh.vertices[v] - face.centroid));
    if (!(h > 0 && norm(tangent) > 0 && face.area > 0))
        throw std::runtime_error("degenerate quadratic face");
    out.frame = {
        face.centroid,
        {tangent / (norm(tangent) * h), cross(face.normal, tangent) / (norm(tangent) * h), {}},
        {0, 1, 2, 4, 5, 7}};
    const auto rule = face_rule(mesh, face);
    Matrix g(6, 6), b(6, nd);
    std::vector<double> mean(6);
    for (const auto& s : rule) {
        const auto v = basis(out.frame, s.x);
        for (std::size_t i = 0; i < 6; ++i) {
            mean[i] += s.weight * v.value[i] / face.area;
            for (std::size_t j = 0; j < 6; ++j)
                g(i, j) += s.weight * dot(v.gradient[i], v.gradient[j]);
        }
    }
    for (std::size_t e = 0; e < n; ++e) {
        const auto next = (e + 1) % n;
        const auto& a = mesh.vertices[face.vertices[e]];
        const auto& z = mesh.vertices[face.vertices[next]];
        const auto conormal = cross(z - a, face.normal); // includes edge length
        for (double t : {.5 - .5 / std::sqrt(3.), .5 + .5 / std::sqrt(3.)}) {
            const auto v = basis(out.frame, a * (1 - t) + z * t);
            const std::array<double, 3> shape{
                (1 - t) * (1 - 2 * t), t * (2 * t - 1), 4 * t * (1 - t)};
            const std::array<std::size_t, 3> dofs{e, next, n + e};
            for (std::size_t i = 1; i < 6; ++i)
                for (std::size_t d = 0; d < 3; ++d)
                    b(i, dofs[d]) += .5 * dot(v.gradient[i], conormal) * shape[d];
        }
    }
    for (std::size_t i = 1; i < 6; ++i)
        b(i, nd - 1) -= face.area * laplacian(out.frame, i);
    out.gram = g;
    for (std::size_t j = 0; j < 6; ++j)
        g(0, j) = mean[j];
    b(0, nd - 1) = 1;
    out.pi = solve_mean(g, b);
    Matrix dofs(nd, 6);
    for (std::size_t i = 0; i < nd; ++i) {
        if (i + 1 == nd) {
            for (std::size_t j = 0; j < 6; ++j)
                dofs(i, j) = mean[j];
        } else {
            const Vec3 x = i < n ? mesh.vertices[face.vertices[i]]
                                 : (mesh.vertices[face.vertices[i - n]] +
                                    mesh.vertices[face.vertices[(i - n + 1) % n]]) *
                                       .5;
            const auto v = basis(out.frame, x);
            for (std::size_t j = 0; j < 6; ++j)
                dofs(i, j) = v.value[j];
        }
    }
    out.pi = reproduce(std::move(out.pi), dofs);
    return out;
}
struct Space {
    std::vector<Dof> dofs;
    std::vector<Local> faces;
    std::vector<std::vector<std::size_t>> cells;
};
Space space(const Mesh& mesh) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::CellOperators);
    Space s;
    std::vector<std::size_t> vertex(mesh.vertices.size(), absent);
    std::set<std::size_t> active;
    std::set<std::array<std::size_t, 2>> edges;
    for (const auto& c : mesh.cells)
        active.insert(c.vertices.begin(), c.vertices.end());
    for (auto v : active) {
        vertex[v] = s.dofs.size();
        s.dofs.push_back({DofKind::Vertex, v, mesh.vertices[v]});
    }
    for (const auto& f : mesh.faces)
        for (std::size_t j = 0; j < f.vertices.size(); ++j) {
            const auto a = f.vertices[j], b = f.vertices[(j + 1) % f.vertices.size()];
            edges.insert({std::min(a, b), std::max(a, b)});
        }
    std::map<std::array<std::size_t, 2>, std::size_t> edge_ids;
    std::size_t key = 0;
    for (const auto& e : edges) {
        edge_ids.emplace(e, s.dofs.size());
        s.dofs.push_back(
            {DofKind::EdgeMidpoint, key++, (mesh.vertices[e[0]] + mesh.vertices[e[1]]) * .5});
    }
    const auto face_start = s.dofs.size();
    for (std::size_t i = 0; i < mesh.faces.size(); ++i)
        s.dofs.push_back({DofKind::FaceMean, i, mesh.faces[i].centroid});
    for (std::size_t i = 0; i < mesh.faces.size(); ++i) {
        const auto& f = mesh.faces[i];
        std::vector<std::size_t> ids;
        for (auto v : f.vertices)
            ids.push_back(vertex.at(v));
        for (std::size_t j = 0; j < f.vertices.size(); ++j) {
            const auto a = f.vertices[j], b = f.vertices[(j + 1) % f.vertices.size()];
            ids.push_back(edge_ids.at({std::min(a, b), std::max(a, b)}));
        }
        ids.push_back(face_start + i);
        s.faces.push_back(face_projection(mesh, f, ids));
    }
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        std::set<std::size_t> ids;
        for (const auto& ref : mesh.cells[e].faces)
            ids.insert(s.faces[ref.face].ids.begin(), s.faces[ref.face].ids.end());
        ids.insert(s.dofs.size());
        s.cells.emplace_back(ids.begin(), ids.end());
        s.dofs.push_back({DofKind::CellMean, e, mesh.cells[e].centroid});
    }
    return s;
}
std::size_t local_index(const Local& cell, std::size_t global) {
    const auto it = std::lower_bound(cell.ids.begin(), cell.ids.end(), global);
    if (it == cell.ids.end() || *it != global)
        throw std::runtime_error("missing quadratic entity key");
    return static_cast<std::size_t>(it - cell.ids.begin());
}
Local cell_projection(const Mesh& mesh, const Space& s, std::size_t e, const Rule& rule) {
    const auto& c = mesh.cells[e];
    Local out;
    out.ids = s.cells[e];
    const auto nd = out.ids.size();
    Vec3 lower = mesh.vertices[c.vertices.front()], upper = lower;
    for (auto v : c.vertices)
        for (std::size_t d = 0; d < 3; ++d) {
            lower[d] = std::min(lower[d], mesh.vertices[v][d]);
            upper[d] = std::max(upper[d], mesh.vertices[v][d]);
        }
    out.frame.origin = c.centroid;
    for (std::size_t d = 0; d < 3; ++d) {
        if (!(upper[d] > lower[d]))
            throw std::runtime_error("degenerate quadratic cell");
        out.frame.axes[d][d] = 1 / (upper[d] - lower[d]);
    }
    Matrix g(10, 10), b(10, nd);
    std::vector<double> mean(10);
    for (const auto& q : rule) {
        const auto v = basis(out.frame, q.x);
        for (std::size_t i = 0; i < 10; ++i) {
            mean[i] += q.weight * v.value[i] / c.volume;
            for (std::size_t j = 0; j < 10; ++j)
                g(i, j) += q.weight * dot(v.gradient[i], v.gradient[j]);
        }
    }
    for (const auto& ref : c.faces) {
        const auto& f = mesh.faces[ref.face];
        const auto& fp = s.faces[ref.face];
        Matrix mixed(10, 6);
        for (const auto& q : face_rule(mesh, f)) {
            const auto v = basis(out.frame, q.x), w = basis(fp.frame, q.x);
            for (std::size_t i = 1; i < 10; ++i)
                for (std::size_t j = 0; j < 6; ++j)
                    mixed(i, j) += q.weight * ref.sign * dot(v.gradient[i], f.normal) * w.value[j];
        }
        const auto face_rhs = multiply(mixed, fp.pi);
        for (std::size_t i = 1; i < 10; ++i)
            for (std::size_t j = 0; j < fp.ids.size(); ++j)
                b(i, local_index(out, fp.ids[j])) += face_rhs(i, j);
    }
    for (std::size_t i = 1; i < 10; ++i)
        b(i, nd - 1) -= c.volume * laplacian(out.frame, i);
    out.gram = g;
    for (std::size_t j = 0; j < 10; ++j)
        g(0, j) = mean[j];
    b(0, nd - 1) = 1;
    out.pi = solve_mean(g, b);
    out.dof_polynomial = Matrix(nd, 10);
    for (std::size_t i = 0; i < nd; ++i) {
        const auto& dof = s.dofs[out.ids[i]];
        std::vector<double> v;
        if (dof.kind == DofKind::FaceMean) {
            v.resize(10);
            const auto& f = mesh.faces[dof.entity];
            for (const auto& q : face_rule(mesh, f)) {
                const auto at = basis(out.frame, q.x);
                for (std::size_t j = 0; j < 10; ++j)
                    v[j] += q.weight * at.value[j] / f.area;
            }
        } else if (dof.kind == DofKind::CellMean) {
            v = mean;
        } else {
            v = basis(out.frame, dof.point).value;
        }
        for (std::size_t j = 0; j < 10; ++j)
            out.dof_polynomial(i, j) = v[j];
    }
    out.pi = reproduce(std::move(out.pi), out.dof_polynomial);
    // A broken orientation, moment or shared-entity map must fail locally.
    const auto identity = multiply(out.pi, out.dof_polynomial);
    for (std::size_t i = 0; i < 10; ++i)
        for (std::size_t j = 0; j < 10; ++j)
            if (std::abs(identity(i, j) - (i == j ? 1. : 0.)) > 2e-9)
                throw std::runtime_error("quadratic polynomial projector is inconsistent");
    return out;
}
Matrix
stiffness(const Matrix& pi, const Matrix& dof_polynomial, const Matrix& energy, double& scale) {
    CellOperator op;
    op.projection = pi;
    op.polynomial_dofs = dof_polynomial;
    return detail::cell_stiffness(op, energy, scale);
}
struct ElasticProjection {
    Matrix pi, dof_polynomial, energy;
};
ElasticProjection elastic_projection(const Mesh& mesh,
                                     const Space& s,
                                     std::size_t e,
                                     const Local& cell,
                                     const Rule& rule,
                                     const Material& m) {
    const auto nd = cell.ids.size();
    const auto& c = mesh.cells[e];
    ElasticProjection out{Matrix(30, 3 * nd), Matrix(3 * nd, 30), Matrix(30, 30)};
    const double length = std::cbrt(c.volume);
    Vec3 size{};
    for (std::size_t d = 0; d < 3; ++d)
        size[d] = 1 / cell.frame.axes[d][d];
    // Moments of (1,y0,y1,y2), accumulated once, rather than thousands of
    // rounded updates to each Gram entry. Canonical P2 gradients are affine.
    std::array<long double, 16> moment{};
    for (const auto& q : rule) {
        const Vec3 y{(q.x[0] - c.centroid[0]) / size[0],
                     (q.x[1] - c.centroid[1]) / size[1],
                     (q.x[2] - c.centroid[2]) / size[2]};
        const std::array<double, 4> v{1, y[0], y[1], y[2]};
        for (std::size_t i = 0; i < 4; ++i)
            for (std::size_t j = 0; j < 4; ++j)
                moment[4 * i + j] += static_cast<long double>(q.weight) * v[i] * v[j];
    }
    std::array<std::array<Vec3, 4>, 10> gradient{};
    for (std::size_t i = 0; i < 10; ++i)
        for (std::size_t d = 0; d < 3; ++d)
            if (powers[i][d]) {
                auto remaining = powers[i];
                --remaining[d];
                std::size_t coordinate = 0;
                for (std::size_t j = 0; j < 3; ++j)
                    if (remaining[j])
                        coordinate = j + 1;
                gradient[i][coordinate][d] = static_cast<double>(powers[i][d]) / size[d];
            }
    for (std::size_t d = 0; d < 3; ++d)
        for (std::size_t i = 0; i < 10; ++i) {
            Vec3 unit{};
            unit[d] = 1;
            for (std::size_t j = 0; j < 30; ++j) {
                long double value = 0;
                for (std::size_t q = 0; q < 4; ++q) {
                    std::array<Vec3, 3> g{};
                    g[j / 10] = gradient[j % 10][q];
                    const auto t = traction(stress(m, g, 0), unit);
                    for (std::size_t r = 0; r < 4; ++r)
                        value += moment[4 * q + r] * dot(gradient[i][r], t);
                }
                out.energy(10 * d + i, j) = static_cast<double>(value);
            }
            for (std::size_t j = 0; j < nd; ++j)
                out.dof_polynomial(3 * j + d, 10 * d + i) = cell.dof_polynomial(j, i);
        }
    // Six exact rigid fields and 24 pure constant/linear strain fields.
    // For linear epsilon, H_i,jk = epsilon_ij,k + epsilon_ik,j - epsilon_jk,i.
    // This separates thin-layer bending from its cancelling shear terms BEFORE
    // integration. It is a polynomial change of basis, not a load-dependent fit.
    Matrix transform(30, 30), constraints(6, 30), rigid(6, 3 * nd);
    for (std::size_t d = 0; d < 3; ++d) {
        transform(10 * d, d) = 1;
        constraints(d, d) = 1;
        constraints(3 + d, 3 + d) = 1;
        rigid(d, 3 * (nd - 1) + d) = 1;
        Vec3 axis{};
        axis[d] = 1;
        for (std::size_t j = 0; j < 3; ++j) {
            Vec3 coordinate{};
            coordinate[j] = size[j] / length;
            const auto rotation = cross(axis, coordinate);
            for (std::size_t i = 0; i < 3; ++i)
                transform(10 * i + 1 + j, 3 + d) = rotation[i];
        }
    }
    constexpr std::array<std::array<std::size_t, 2>, 6> pairs{
        {{0, 0}, {1, 1}, {2, 2}, {0, 1}, {1, 2}, {0, 2}}};
    std::array<std::array<double, 6>, 30> sigma{};
    std::array<std::size_t, 30> coordinate{}, strain_component{};
    std::array<double, 30> amplitude{};
    for (std::size_t degree = 0; degree < 4; ++degree)
        for (std::size_t component = 0; component < 6; ++component) {
            const auto mode = 6 + 6 * degree + component;
            const auto [a, b] = pairs[component];
            coordinate[mode] = degree;
            strain_component[mode] = component;
            std::array<Vec3, 3> epsilon{};
            epsilon[a][b] = epsilon[b][a] = 1;
            sigma[mode] = stress(m, epsilon, 0);
            if (degree == 0) {
                for (std::size_t i = 0; i < 3; ++i)
                    for (std::size_t j = 0; j < 3; ++j)
                        transform(10 * i + 1 + j, mode) = epsilon[i][j] * size[j];
            } else {
                const auto derivative = [&](std::size_t i, std::size_t j, std::size_t k) {
                    return k + 1 == degree ? epsilon[i][j] / size[k] : 0.;
                };
                for (std::size_t i = 0; i < 3; ++i)
                    for (std::size_t j = 4; j < 10; ++j) {
                        std::array<std::size_t, 2> indices{};
                        std::size_t count = 0;
                        for (std::size_t d = 0; d < 3; ++d)
                            for (unsigned k = 0; k < powers[j][d]; ++k)
                                indices[count++] = d;
                        const auto r = indices[0], t = indices[1];
                        const double h =
                            derivative(i, r, t) + derivative(i, t, r) - derivative(r, t, i);
                        transform(10 * i + j, mode) = h * size[r] * size[t] * (r == t ? .5 : 1.);
                    }
            }
            const double energy = sigma[mode][component] * (a == b ? 1. : 2.) *
                                  static_cast<double>(moment[4 * degree + degree]);
            amplitude[mode] = detail::energy_amplitude(energy);
            for (auto& x : sigma[mode])
                x *= amplitude[mode];
            for (std::size_t i = 0; i < 30; ++i)
                transform(i, mode) *= amplitude[mode];
            for (std::size_t d = 0; d < 3; ++d)
                for (std::size_t j = 0; j < 10; ++j)
                    constraints(d, mode) +=
                        cell.dof_polynomial(nd - 1, j) * transform(10 * d + j, mode);
        }
    Matrix energy(30, 30), rhs(30, 3 * nd);
    for (std::size_t i = 6; i < 30; ++i)
        for (std::size_t j = 6; j < 30; ++j) {
            const auto component = strain_component[j];
            const auto [a, b] = pairs[component];
            energy(i, j) = sigma[i][component] * amplitude[j] * (a == b ? 1. : 2.) *
                           static_cast<double>(moment[4 * coordinate[i] + coordinate[j]]);
        }
    for (const auto& ref : c.faces) {
        const auto& face = mesh.faces[ref.face];
        const auto& fp = s.faces[ref.face];
        const auto normal = face.normal * ref.sign;
        Matrix mixed(30, 18);
        for (const auto& q : face_rule(mesh, face)) {
            const auto w = basis(fp.frame, q.x);
            for (std::size_t i = 6; i < 30; ++i) {
                const auto k = coordinate[i];
                const double y = k == 0 ? 1. : (q.x[k - 1] - c.centroid[k - 1]) / size[k - 1];
                const auto t = traction(sigma[i], normal) * y;
                for (std::size_t d = 0; d < 3; ++d)
                    for (std::size_t j = 0; j < 6; ++j)
                        mixed(i, 6 * d + j) += q.weight * t[d] * w.value[j];
            }
        }
        for (std::size_t j = 0; j < fp.ids.size(); ++j) {
            const auto index = local_index(cell, fp.ids[j]);
            for (std::size_t i = 6; i < 30; ++i)
                for (std::size_t d = 0; d < 3; ++d) {
                    long double value = 0;
                    for (std::size_t k = 0; k < 6; ++k)
                        value += static_cast<long double>(mixed(i, 6 * d + k)) * fp.pi(k, j);
                    rhs(i, 3 * index + d) += static_cast<double>(value);
                }
        }
        const auto index = local_index(cell, fp.ids.back());
        for (std::size_t d = 0; d < 3; ++d) {
            Vec3 unit{};
            unit[d] = 1;
            const auto rotation = cross(normal, unit) * (length * face.area / (2 * c.volume));
            for (std::size_t a = 0; a < 3; ++a)
                rigid(3 + a, 3 * index + d) += rotation[a];
        }
    }
    for (std::size_t i = 6; i < 30; ++i)
        if (coordinate[i] != 0) {
            const auto k = coordinate[i] - 1;
            Vec3 direction{};
            direction[k] = 1 / size[k];
            const auto div = traction(sigma[i], direction);
            for (std::size_t d = 0; d < 3; ++d)
                rhs(i, 3 * (nd - 1) + d) -= c.volume * div[d];
        }
    Matrix augmented(36, 36), load(36, 3 * nd);
    for (std::size_t i = 0; i < 30; ++i) {
        for (std::size_t j = 0; j < 30; ++j)
            augmented(i, j) = energy(i, j);
        for (std::size_t j = 0; j < 3 * nd; ++j)
            load(i, j) = rhs(i, j);
    }
    for (std::size_t a = 0; a < 6; ++a) {
        for (std::size_t i = 0; i < 30; ++i)
            augmented(30 + a, i) = augmented(i, 30 + a) = constraints(a, i);
        for (std::size_t j = 0; j < 3 * nd; ++j)
            load(30 + a, j) = rigid(a, j);
    }
    const auto solved = solve_dense(std::move(augmented), std::move(load));
    Matrix coefficients(30, 3 * nd);
    for (std::size_t i = 0; i < 30; ++i)
        for (std::size_t j = 0; j < 3 * nd; ++j)
            coefficients(i, j) = solved(i, j);
    out.pi = multiply(transform, coefficients);
    out.pi = reproduce(std::move(out.pi), out.dof_polynomial, 2e-8);
    const auto identity = multiply(out.pi, out.dof_polynomial);
    for (std::size_t i = 0; i < 30; ++i)
        for (std::size_t j = 0; j < 30; ++j)
            if (std::abs(identity(i, j) - (i == j ? 1. : 0.)) > 2e-8)
                throw std::runtime_error("quadratic elastic energy projector is inconsistent");
    return out;
}

bool valid(const Material& m) {
    return std::isfinite(m.conductivity) && m.conductivity > 0 && std::isfinite(m.young) &&
           m.young > 0 && std::isfinite(m.poisson) && m.poisson > -1 && m.poisson < .5 &&
           std::isfinite(m.expansion);
}
std::optional<double>
prescribed(const Mesh& mesh, const Dof& dof, const Problem& p, std::size_t component) {
    if (dof.kind == DofKind::Vertex || dof.kind == DofKind::EdgeMidpoint)
        return p.dirichlet(dof.point, component);
    const auto center = p.dirichlet(dof.point, component);
    if (!center)
        return std::nullopt;
    const auto rule = dof.kind == DofKind::FaceMean ? face_rule(mesh, mesh.faces[dof.entity])
                                                    : cell_rule(mesh, dof.entity);
    const double measure =
        dof.kind == DofKind::FaceMean ? mesh.faces[dof.entity].area : mesh.cells[dof.entity].volume;
    return integrate(rule,
                     [&](const Vec3& x) {
                         const auto v = p.dirichlet(x, component);
                         if (!v || !std::isfinite(*v))
                             throw std::runtime_error(
                                 "mixed or nonfinite prescribed quadratic moment");
                         return *v;
                     }) /
           measure;
}
Result<Solution>
solve(const Mesh& mesh,
      const Problem& p,
      std::size_t components,
      std::span<const double> initial = {},
      detail::FineOperator mode = detail::FineOperator::Assembled,
      bool recompute = false,
      const std::function<Vec3(const Vec3&, const Vec3&, int, int)>& interface_source = {},
      std::size_t setup_entry_budget = 40000000) {
    cutcell_memory::MemScope memory_scope(components == 1 ? cutcell_memory::MemCategory::HeatMatrix
                                                          : cutcell_memory::MemCategory::Other);
    try {
        const auto pure = validate_material_cells(mesh);
        if (!pure)
            return {std::nullopt, pure.error};
        if (!p.temperature_gradient.empty() && p.temperature_gradient.size() != mesh.cells.size())
            return {std::nullopt, "quadratic temperature gradient dimension mismatch"};
        if (!p.dirichlet || mesh.cells.empty() ||
            (components == 3 && p.delta_temperature.size() != mesh.cells.size()))
            return {std::nullopt, "missing quadratic constraints, cells or thermal data"};
        for (const auto& c : mesh.cells) {
            const auto material = p.materials.find(c.material);
            if (material == p.materials.end() || !valid(material->second))
                return {std::nullopt, "missing or nonphysical quadratic material"};
        }
        auto s = space(mesh);
        Solution out;
        out.dofs = s.dofs;
        out.system = std::make_shared<System>();
        for (const auto& face : s.faces) {
            cutcell_memory::MemScope face_memory_scope(cutcell_memory::MemCategory::CellOperators);
            out.system->faces.push_back({face.ids, face.frame.origin, face.frame.axes, face.pi});
        }
        out.values.resize(components * s.dofs.size());
        if (!initial.empty() && initial.size() != out.values.size())
            return {std::nullopt, "quadratic initial field dimension mismatch"};
        std::vector<std::size_t> free(out.values.size(), absent);
        for (std::size_t i = 0; i < s.dofs.size(); ++i)
            for (std::size_t d = 0; d < components; ++d) {
                const auto v = prescribed(mesh, s.dofs[i], p, d);
                if (v) {
                    if (!std::isfinite(*v))
                        return {std::nullopt, "nonfinite quadratic constraint"};
                    out.values[components * i + d] = *v;
                } else {
                    free[components * i + d] = out.free_dofs++;
                }
            }
        if (out.values.size() - out.free_dofs < (components == 1 ? 1U : 6U))
            return {std::nullopt, "insufficient quadratic essential constraints"};
        const bool packed = mode == detail::FineOperator::CellPacked;
        if (packed && (components != 3 || p.verification_direct))
            return {std::nullopt, "CellPacked requires iterative mechanics"};
        auto packed_storage = std::make_shared<detail::PackedData>();
        packed_storage->setup_entry_budget = setup_entry_budget;
        packed_storage->recompute = recompute;
        CsrMatrix matrix;
        if (!packed) {
            cutcell_memory::MemScope matrix_memory_scope(
                components == 1 ? cutcell_memory::MemCategory::HeatMatrix
                                : cutcell_memory::MemCategory::MechanicsCsr);
            // Symbolic assembly on scalar entities needs ~1/9 of a component
            // graph. Allocate CSR exactly once; avoid one tree allocation per entry.
            std::vector<std::vector<std::size_t>> graph(s.dofs.size());
            for (const auto& ids : s.cells)
                for (auto i : ids)
                    graph[i].insert(graph[i].end(), ids.begin(), ids.end());
            for (auto& row : graph) {
                std::sort(row.begin(), row.end());
                row.erase(std::unique(row.begin(), row.end()), row.end());
            }
            matrix.offsets.push_back(0);
            for (std::size_t full = 0; full < free.size(); ++full)
                if (free[full] != absent) {
                    std::size_t count = 0;
                    for (auto node : graph[full / components])
                        for (std::size_t d = 0; d < components; ++d)
                            if (free[components * node + d] != absent)
                                ++count;
                    matrix.offsets.push_back(matrix.offsets.back() + count);
                }
            matrix.columns.reserve(matrix.offsets.back());
            matrix.values.resize(matrix.offsets.back());
            for (std::size_t full = 0; full < free.size(); ++full)
                if (free[full] != absent)
                    for (auto node : graph[full / components])
                        for (std::size_t d = 0; d < components; ++d)
                            if (free[components * node + d] != absent)
                                matrix.columns.push_back(free[components * node + d]);
            graph.clear();
            graph.shrink_to_fit();
        }
        std::vector<double> rhs(out.free_dofs);
        for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
            cutcell_memory::MemScope cell_memory_scope(cutcell_memory::MemCategory::CellOperators);
            const auto rule = cell_rule(mesh, e);
            auto local = cell_projection(mesh, s, e, rule);
            const auto& material = p.materials.at(mesh.cells[e].material);
            Matrix field_pi = local.pi, energy = local.gram, polynomial_dofs = local.dof_polynomial;
            if (components == 1) {
                for (auto& value : energy.entries)
                    value *= material.conductivity;
            } else {
                auto elastic = elastic_projection(mesh, s, e, local, rule, material);
                field_pi = std::move(elastic.pi);
                energy = std::move(elastic.energy);
                polynomial_dofs = std::move(elastic.dof_polynomial);
            }
            double stabilization_scale = 0;
            const auto k = stiffness(field_pi, polynomial_dofs, energy, stabilization_scale);
            out.system->cells.push_back(
                {local.ids, std::move(field_pi), std::move(polynomial_dofs), stabilization_scale});
            Polynomial polynomial;
            polynomial.origin = local.frame.origin;
            for (std::size_t d = 0; d < 3; ++d)
                polynomial.inverse_size[d] = local.frame.axes[d][d];
            polynomial.coefficients.resize(components);
            out.cells.push_back(std::move(polynomial));
            const auto nd = local.ids.size();
            if (packed) {
                detail::PackedCell cell;
                for (std::size_t i = 0; i < nd * components; ++i)
                    cell.indices.push_back(
                        free[components * local.ids[i / components] + i % components]);
                if (recompute)
                    cell.energy = energy;
                else {
                    cell.upper.reserve(k.rows * (k.rows + 1) / 2);
                    for (std::size_t i = 0; i < k.rows; ++i)
                        for (std::size_t j = i; j < k.cols; ++j)
                            cell.upper.push_back(k(i, j));
                }
                packed_storage->cells.push_back(std::move(cell));
            }
            std::vector<double> polynomial_load(10 * components), load(nd * components);
            if (p.source)
                for (const auto& q : rule) {
                    const auto f = p.source(q.x, mesh.cells[e].material);
                    if (!std::isfinite(norm(f)))
                        throw std::runtime_error("nonfinite quadratic source");
                    const auto v = basis(local.frame, q.x);
                    for (std::size_t d = 0; d < components; ++d)
                        for (std::size_t i = 0; i < 10; ++i)
                            polynomial_load[10 * d + i] += q.weight * f[d] * v.value[i];
                }
            for (std::size_t d = 0; d < components; ++d)
                for (std::size_t i = 0; i < nd; ++i)
                    for (std::size_t j = 0; j < 10; ++j)
                        load[components * i + d] += polynomial_load[10 * d + j] * local.pi(j, i);
            if (components == 3) {
                const double dt = p.delta_temperature[e];
                if (!std::isfinite(dt))
                    throw std::runtime_error("nonfinite quadratic temperature");
                // Constant thermal stress acts on the true mean face trace.
                const auto negative_thermal = stress(material, {}, dt);
                for (const auto& ref : mesh.cells[e].faces) {
                    const auto& face = mesh.faces[ref.face];
                    const auto index = local_index(local, s.faces[ref.face].ids.back());
                    const auto force =
                        traction(negative_thermal, face.normal) * (-ref.sign * face.area);
                    for (std::size_t d = 0; d < 3; ++d)
                        load[3 * index + d] += force[d];
                }
                if (!p.temperature_gradient.empty()) {
                    const auto gradient = p.temperature_gradient[e];
                    if (!std::isfinite(norm(gradient)))
                        throw std::runtime_error("nonfinite quadratic temperature gradient");
                    const double ca =
                        material.young * material.expansion / (1 - 2 * material.poisson);
                    // Exact enhanced-VEM pairing for the actual affine heat field:
                    // int_E ca*T div(v) = int_dE ca*T v.n - int_E ca*grad(T).v.
                    // P1 face moments are given by Pi^0_2; the volume term uses
                    // the actual cell-mean DOF, retaining all computable moments.
                    for (const auto& ref : mesh.cells[e].faces) {
                        const auto& face = mesh.faces[ref.face];
                        const auto& fp = s.faces[ref.face];
                        std::array<double, 6> moments{};
                        for (const auto& q : face_rule(mesh, face)) {
                            const double t = dot(gradient, q.x - mesh.cells[e].centroid);
                            const auto b = basis(fp.frame, q.x);
                            for (std::size_t j = 0; j < 6; ++j)
                                moments[j] += q.weight * t * b.value[j];
                        }
                        for (std::size_t i = 0; i < fp.ids.size(); ++i) {
                            double weight = 0;
                            for (std::size_t j = 0; j < 6; ++j)
                                weight += moments[j] * fp.pi(j, i);
                            for (std::size_t d = 0; d < 3; ++d)
                                load[3 * local_index(local, fp.ids[i]) + d] +=
                                    ca * ref.sign * face.normal[d] * weight;
                        }
                    }
                    for (std::size_t d = 0; d < 3; ++d)
                        load[3 * (nd - 1) + d] -= ca * mesh.cells[e].volume * gradient[d];
                }
            }
            for (std::size_t i = 0; i < nd * components; ++i) {
                const auto global_i = components * local.ids[i / components] + i % components;
                const auto row = free[global_i];
                if (row == absent)
                    continue;
                rhs[row] += load[i];
                for (std::size_t j = 0; j < nd * components; ++j) {
                    const auto global_j = components * local.ids[j / components] + j % components;
                    if (free[global_j] == absent)
                        rhs[row] -= k(i, j) * out.values[global_j];
                    else if (!packed) {
                        const auto first = matrix.columns.begin() +
                                           static_cast<std::ptrdiff_t>(matrix.offsets[row]);
                        const auto last = matrix.columns.begin() +
                                          static_cast<std::ptrdiff_t>(matrix.offsets[row + 1]);
                        const auto pos = std::lower_bound(first, last, free[global_j]);
                        if (pos == last || *pos != free[global_j])
                            throw std::runtime_error("quadratic symbolic assembly mismatch");
                        matrix.values[static_cast<std::size_t>(pos - matrix.columns.begin())] +=
                            k(i, j);
                    }
                }
            }
        }
        if (p.neumann || interface_source)
            for (std::size_t f = 0; f < mesh.faces.size(); ++f) {
                const auto& face = mesh.faces[f];
                const bool boundary = face.owners.size() == 1;
                if ((boundary && !p.neumann) ||
                    (!boundary &&
                     (!interface_source || face.owners.size() != 2 ||
                      mesh.cells[face.owners[0]].material == mesh.cells[face.owners[1]].material)))
                    continue;
                const auto& local = s.faces[f];
                std::vector<double> polynomial_load(6 * components);
                for (const auto& q : face_rule(mesh, face)) {
                    const auto flux =
                        boundary ? p.neumann(q.x, face.normal, mesh.cells[face.owners[0]].material)
                                 : interface_source(q.x,
                                                    face.normal,
                                                    mesh.cells[face.owners[0]].material,
                                                    mesh.cells[face.owners[1]].material);
                    if (!std::isfinite(norm(flux)))
                        throw std::runtime_error("nonfinite quadratic flux");
                    const auto v = basis(local.frame, q.x);
                    for (std::size_t d = 0; d < components; ++d)
                        for (std::size_t j = 0; j < 6; ++j)
                            polynomial_load[6 * d + j] += q.weight * flux[d] * v.value[j];
                }
                for (std::size_t i = 0; i < local.ids.size(); ++i)
                    for (std::size_t d = 0; d < components; ++d) {
                        const auto row = free[components * local.ids[i] + d];
                        if (row == absent)
                            continue;
                        for (std::size_t j = 0; j < 6; ++j)
                            rhs[row] += polynomial_load[6 * d + j] * local.pi(j, i);
                    }
            }
        // Geometry/projection work buffers are dead before preconditioner setup.
        s = Space{};
        auto& system = *out.system;
        system.verification_direct = p.verification_direct;
        system.components = components;
        for (const auto& dof : out.dofs)
            system.points.push_back(dof.point);
        system.free_indices.resize(out.free_dofs);
        system.ordering_points.resize(out.free_dofs);
        for (std::size_t i = 0; i < free.size(); ++i)
            if (free[i] != absent) {
                system.free_indices[free[i]] = i;
                system.ordering_points[free[i]] = out.dofs[i / components].point;
            }
        system.solver_space = components == 3
                                  ? vertex_auxiliary_space(mesh, out.dofs, system.free_indices)
                                  : amg_space(system.points, system.free_indices, components);
        if (packed)
            detail::attach_packed(system, std::move(packed_storage));
        if (std::getenv("CHIPCAE_CUTCELL_AMG_TRACE")) {
            std::size_t cell_bytes = 0, face_bytes = 0;
            for (const auto& op : system.cells)
                cell_bytes += sizeof(std::size_t) * op.ids.capacity() +
                              sizeof(double) * (op.projection.entries.capacity() +
                                                op.polynomial_dofs.entries.capacity());
            for (const auto& op : system.faces)
                face_bytes += sizeof(std::size_t) * op.ids.capacity() +
                              sizeof(double) * op.projection.entries.capacity();
#if defined(__linux__)
            std::ifstream status("/proc/self/status");
            std::string line;
            while (std::getline(status, line))
                if (line.starts_with("VmRSS:"))
                    std::cerr << "k2_after_assembly " << line << std::endl;
#endif
            std::cerr << "k2_storage n=" << out.free_dofs << " nnz=" << matrix.values.size()
                      << " csr_bytes="
                      << sizeof(std::size_t) *
                                 (matrix.offsets.capacity() + matrix.columns.capacity()) +
                             sizeof(double) * matrix.values.capacity()
                      << " cell_operator_bytes=" << cell_bytes
                      << " face_operator_bytes=" << face_bytes << std::endl;
        }
        out.extended_values.assign(out.values.begin(), out.values.end());
        if (p.verification_direct) {
            const auto linear = sparse_direct(matrix, rhs, 2e-13, system.ordering_points);
            if (!linear)
                return {std::nullopt, linear.error};
            out.solver_stats.solver = "verification-direct";
            out.iterations = linear.value->iterations;
            out.relative_residual = linear.value->relative_residual;
            for (std::size_t i = 0; i < free.size(); ++i)
                if (free[i] != absent)
                    out.extended_values[i] = linear.value->x[free[i]];
        } else {
            std::vector<double> warm(out.free_dofs);
            if (!initial.empty())
                for (std::size_t i = 0; i < free.size(); ++i)
                    if (free[i] != absent)
                        warm[free[i]] = initial[i];
            const auto linear = packed ? detail::amg_cg_cell(system, rhs, warm)
                                       : amg_cg(matrix, rhs, system.solver_space, warm);
            if (!linear)
                return {std::nullopt, linear.error};
            out.solver_stats = *linear.value;
            out.iterations = linear.value->iterations;
            out.relative_residual = linear.value->relative_residual;
            for (std::size_t i = 0; i < free.size(); ++i)
                if (free[i] != absent)
                    out.extended_values[i] = linear.value->x[free[i]];
        }
        for (std::size_t i = 0; i < free.size(); ++i)
            out.values[i] = static_cast<double>(out.extended_values[i]);
        for (std::size_t e = 0; e < out.cells.size(); ++e) {
            const auto& op = system.cells[e];
            auto& poly = out.cells[e];
            for (std::size_t i = 0; i < 10 * components; ++i) {
                long double coefficient = 0;
                for (std::size_t j = 0; j < components * op.ids.size(); ++j)
                    coefficient +=
                        static_cast<long double>(op.projection(i, j)) *
                        out.extended_values[components * op.ids[j / components] + j % components];
                poly.coefficients[i / 10][i % 10] = static_cast<double>(coefficient);
            }
        }
        out.system->matrix = std::move(matrix);
        out.system->rhs = std::move(rhs);
        out.system->free_indices.resize(out.free_dofs);
        for (std::size_t i = 0; i < free.size(); ++i)
            if (free[i] != absent)
                out.system->free_indices[free[i]] = i;
        return {std::move(out), {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}
} // namespace

double
integrate_cell(const Mesh& mesh, std::size_t cell, const std::function<double(const Vec3&)>& f) {
    return integrate(cell_rule(mesh, cell), f);
}
double
integrate_face(const Mesh& mesh, const Face& face, const std::function<double(const Vec3&)>& f) {
    return integrate(face_rule(mesh, face), f);
}
double Polynomial::value(const Vec3& x, std::size_t component) const {
    const Frame f{
        origin,
        {Vec3{inverse_size[0], 0, 0}, Vec3{0, inverse_size[1], 0}, Vec3{0, 0, inverse_size[2]}}};
    const auto v = basis(f, x);
    return std::inner_product(
        v.value.begin(), v.value.end(), coefficients.at(component).begin(), 0.);
}
Vec3 Polynomial::gradient(const Vec3& x, std::size_t component) const {
    const Frame f{
        origin,
        {Vec3{inverse_size[0], 0, 0}, Vec3{0, inverse_size[1], 0}, Vec3{0, 0, inverse_size[2]}}};
    const auto v = basis(f, x);
    Vec3 g{};
    for (std::size_t i = 0; i < 10; ++i)
        g = g + v.gradient[i] * coefficients.at(component)[i];
    return g;
}

std::vector<Dof> layout(const Mesh& mesh) {
    return space(mesh).dofs;
}
Result<Solution> solve_heat(const Mesh& mesh, const Problem& p) {
    return solve(mesh, p, 1);
}
Result<Solution>
solve_mechanics(const Mesh& mesh, const Problem& p, std::span<const double> initial) {
    constexpr auto default_operator = detail::FineOperator::Assembled;
    return solve(mesh,
                 p,
                 3,
                 initial,
                 p.verification_direct ? detail::FineOperator::Assembled : default_operator);
}

Result<Solution> detail::solve_mechanics_with(const Mesh& mesh,
                                              const Problem& p,
                                              FineOperator mode,
                                              std::span<const double> initial) {
    return solve(mesh, p, 3, initial, mode);
}
Result<Solution> detail::solve_mechanics_recomputed(const Mesh& mesh,
                                                    const Problem& p,
                                                    std::span<const double> initial) {
    return solve(mesh, p, 3, initial, FineOperator::CellPacked, true);
}
Polynomial basis_function(const Solution& s, std::size_t cell, std::size_t column) {
    auto poly = s.cells.at(cell);
    const auto& op = s.system->cells.at(cell);
    for (std::size_t d = 0; d < poly.coefficients.size(); ++d)
        for (std::size_t i = 0; i < 10; ++i)
            poly.coefficients[d][i] = op.projection(10 * d + i, column);
    return poly;
}
std::array<Vec3, 3> hessian(const Polynomial& p, std::size_t component) {
    const auto& c = p.coefficients.at(component);
    const auto& s = p.inverse_size;
    return {Vec3{2 * c[4] * s[0] * s[0], c[7] * s[0] * s[1], c[9] * s[0] * s[2]},
            Vec3{c[7] * s[0] * s[1], 2 * c[5] * s[1] * s[1], c[8] * s[1] * s[2]},
            Vec3{c[9] * s[0] * s[2], c[8] * s[1] * s[2], 2 * c[6] * s[2] * s[2]}};
}
double face_value(const FaceOperator& face,
                  std::span<const double> values,
                  const Vec3& x,
                  std::size_t components,
                  std::size_t component) {
    const Frame frame{face.origin, face.axes, {0, 1, 2, 4, 5, 7}};
    const auto v = basis(frame, x);
    long double sum = 0;
    for (std::size_t i = 0; i < 6; ++i) {
        long double coefficient = 0;
        for (std::size_t j = 0; j < face.ids.size(); ++j)
            coefficient += static_cast<long double>(face.projection(i, j)) *
                           values[components * face.ids[j] + component];
        sum += coefficient * v.value[i];
    }
    return static_cast<double>(sum);
}
Result<Solution> solve_adjoint(const Solution& primal, std::span<const double> load) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::DwrDual);
    if (!primal.system || load.size() != primal.values.size())
        return {std::nullopt, "quadratic adjoint load dimension mismatch"};
    const auto& sys = *primal.system;
    std::vector<double> rhs(sys.free_indices.size());
    for (std::size_t i = 0; i < rhs.size(); ++i)
        rhs[i] = load[sys.free_indices[i]];
    Solution out = primal;
    out.values.assign(load.size(), 0);
    out.extended_values.assign(load.size(), 0);
    if (sys.verification_direct) {
        const auto solved = sparse_direct(sys.matrix, rhs, 2e-13, sys.ordering_points);
        if (!solved)
            return {std::nullopt, solved.error};
        out.iterations = solved.value->iterations;
        out.relative_residual = solved.value->relative_residual;
        for (std::size_t i = 0; i < rhs.size(); ++i)
            out.extended_values[sys.free_indices[i]] = solved.value->x[i];
    } else {
        const auto solved = detail::packed_data(sys) ? detail::amg_cg_cell(sys, rhs)
                                                     : amg_cg(sys.matrix, rhs, sys.solver_space);
        if (!solved)
            return {std::nullopt, solved.error};
        out.solver_stats = *solved.value;
        out.iterations = solved.value->iterations;
        out.relative_residual = solved.value->relative_residual;
        for (std::size_t i = 0; i < rhs.size(); ++i)
            out.extended_values[sys.free_indices[i]] = solved.value->x[i];
    }
    for (std::size_t i = 0; i < load.size(); ++i)
        out.values[i] = static_cast<double>(out.extended_values[i]);
    const auto components = out.cells.front().coefficients.size();
    for (std::size_t e = 0; e < out.cells.size(); ++e) {
        const auto& op = sys.cells[e];
        for (std::size_t i = 0; i < 10 * components; ++i) {
            long double sum = 0;
            for (std::size_t j = 0; j < components * op.ids.size(); ++j)
                sum += static_cast<long double>(op.projection(i, j)) *
                       out.extended_values[components * op.ids[j / components] + j % components];
            out.cells[e].coefficients[i / 10][i % 10] = static_cast<double>(sum);
        }
    }
    return {std::move(out), {}};
}
} // namespace chipcae::adapt::cutcell::k2

namespace chipcae::adapt::cutcell::k2::detail {
double energy_amplitude(double energy) {
    if (!(energy > 0) || !std::isfinite(energy))
        throw std::runtime_error("nonpositive or nonfinite elastic polynomial energy");
    return 1 / std::sqrt(energy);
}
} // namespace chipcae::adapt::cutcell::k2::detail

namespace chipcae::adapt::cutcell::k2::detail {
Result<bool> visit_mechanics_projections(
    const Mesh& mesh,
    const Materials& materials,
    const std::function<void(
        std::size_t, std::span<const Dof>, const CellOperator&, const Polynomial&, const Matrix&)>&
        visitor) {
    try {
        const auto s = space(mesh);
        for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
            const auto rule = cell_rule(mesh, e);
            const auto local = cell_projection(mesh, s, e, rule);
            auto elastic =
                elastic_projection(mesh, s, e, local, rule, materials.at(mesh.cells[e].material));
            const CellOperator op{
                local.ids, std::move(elastic.pi), std::move(elastic.dof_polynomial), 0};
            Polynomial frame;
            frame.origin = local.frame.origin;
            for (std::size_t d = 0; d < 3; ++d)
                frame.inverse_size[d] = local.frame.axes[d][d];
            frame.coefficients.resize(3);
            visitor(e, s.dofs, op, frame, local.pi);
        }
        return {true, {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}

Result<Solution> solve_mechanics_with_interface_source(
    const Mesh& mesh,
    const Problem& problem,
    const std::function<Vec3(const Vec3&, const Vec3&, int, int)>& source,
    FineOperator mode,
    std::size_t setup_entry_budget) {
    if (!source)
        return {std::nullopt, "missing manufactured interface surface source"};
    if (setup_entry_budget == 0 ||
        setup_entry_budget > (8192ULL * 1048576) / (sizeof(std::size_t) + sizeof(double)))
        return {std::nullopt, "invalid diagnostic setup entry budget"};
    return solve(mesh, problem, 3, {}, mode, false, source, setup_entry_budget);
}
} // namespace chipcae::adapt::cutcell::k2::detail
