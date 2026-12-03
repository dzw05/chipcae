#include "chipcae/adapt/cutcell/quadrature.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <numeric>
#include <set>

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell {
namespace {
std::array<double, 10> basis(const Vec3& x) {
    return {1,
            x[0],
            x[1],
            x[2],
            x[0] * x[0],
            x[1] * x[1],
            x[2] * x[2],
            x[0] * x[1],
            x[1] * x[2],
            x[0] * x[2]};
}
Result<std::array<double, 10>> least_squares(const std::vector<std::array<double, 10>>& rows,
                                             std::span<const double> rhs) {
    constexpr std::size_t n = 10;
    const auto m = rows.size();
    if (m < n)
        return {std::nullopt, "quadratic vertex patch has fewer than ten samples"};
    std::array<std::vector<double>, n> columns;
    for (std::size_t j = 0; j < n; ++j) {
        columns[j].resize(m);
        for (std::size_t i = 0; i < m; ++i)
            columns[j][i] = rows[i][j];
    }
    Matrix r(n, n);
    std::array<std::size_t, n> permutation;
    std::iota(permutation.begin(), permutation.end(), 0);
    std::array<double, n> qt{}, solution{}, coefficients{};
    const auto inner = [](const auto& a, const auto& b) {
        return std::inner_product(a.begin(), a.end(), b.begin(), 0.);
    };
    for (std::size_t k = 0; k < n; ++k) {
        std::size_t pivot = k;
        double largest = inner(columns[k], columns[k]);
        for (std::size_t j = k + 1; j < n; ++j) {
            const double v = inner(columns[j], columns[j]);
            if (v > largest) {
                largest = v;
                pivot = j;
            }
        }
        if (!(largest > 1e-20 * static_cast<double>(m)))
            return {std::nullopt, "rank-deficient quadratic vertex patch"};
        if (pivot != k) {
            std::swap(columns[k], columns[pivot]);
            std::swap(permutation[k], permutation[pivot]);
            for (std::size_t i = 0; i < k; ++i)
                std::swap(r(i, k), r(i, pivot));
        }
        r(k, k) = std::sqrt(largest);
        for (double& v : columns[k])
            v /= r(k, k);
        qt[k] = inner(columns[k], rhs);
        for (std::size_t j = k + 1; j < n; ++j) {
            r(k, j) = inner(columns[k], columns[j]);
            for (std::size_t i = 0; i < m; ++i)
                columns[j][i] -= r(k, j) * columns[k][i];
            // Reorthogonalisation prevents a near-planar patch from losing its quadratic terms.
            const double correction = inner(columns[k], columns[j]);
            r(k, j) += correction;
            for (std::size_t i = 0; i < m; ++i)
                columns[j][i] -= correction * columns[k][i];
        }
    }
    for (std::size_t ii = n; ii > 0; --ii) {
        const auto i = ii - 1;
        double value = qt[i];
        for (std::size_t j = i + 1; j < n; ++j)
            value -= r(i, j) * solution[j];
        solution[i] = value / r(i, i);
    }
    for (std::size_t j = 0; j < n; ++j)
        coefficients[permutation[j]] = solution[j];
    return {coefficients, {}};
}
} // namespace
double Quadratic::operator()(const Vec3& point) const {
    const auto monomials = basis((point - origin) / scale);
    return std::inner_product(coefficients.begin(), coefficients.end(), monomials.begin(), 0.);
}
double
integrate_face(const Mesh& mesh, const Face& face, const std::function<double(const Vec3&)>& f) {
    const auto& a = mesh.vertices[face.vertices[0]];
    double result = 0;
    for (std::size_t j = 1; j + 1 < face.vertices.size(); ++j) {
        const auto& b = mesh.vertices[face.vertices[j]];
        const auto& c = mesh.vertices[face.vertices[j + 1]];
        const double area = norm(cross(b - a, c - a)) * .5;
        result += area / 3 *
                  (f(a * (2. / 3) + b / 6 + c / 6) + f(a / 6 + b * (2. / 3) + c / 6) +
                   f(a / 6 + b / 6 + c * (2. / 3)));
    }
    return result;
}
double
integrate_cell(const Mesh& mesh, std::size_t e, const std::function<double(const Vec3&)>& f) {
    const double a = (5 + 3 * std::sqrt(5.)) / 20, b = (5 - std::sqrt(5.)) / 20;
    double result = 0;
    for (auto piece : mesh.cells[e].pieces) {
        const auto& p = mesh.pieces[piece];
        const auto& o = p.centroid;
        for (const auto& face : p.polygons)
            for (std::size_t j = 1; j + 1 < face.size(); ++j) {
                const std::array<Vec3, 4> points{
                    o, mesh.vertices[face[0]], mesh.vertices[face[j]], mesh.vertices[face[j + 1]]};
                const double volume = dot(points[1] - o, cross(points[2] - o, points[3] - o)) / 6;
                const auto sum = points[0] + points[1] + points[2] + points[3];
                for (const auto& x : points)
                    result += volume / 4 * f(sum * b + x * (a - b));
            }
    }
    return result;
}
Result<std::vector<std::array<Quadratic, 3>>> enrich(const Mesh& mesh, const Field& field) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::Enrichment);
    if (field.components < 1 || field.components > 3 ||
        field.nodal.size() != mesh.vertices.size() * field.components)
        return {std::nullopt, "invalid enrichment field dimensions"};
    std::vector<std::vector<std::size_t>> touching(mesh.vertices.size());
    for (std::size_t e = 0; e < mesh.cells.size(); ++e)
        for (auto v : mesh.cells[e].vertices)
            touching[v].push_back(e);
    std::vector<std::array<Quadratic, 3>> output(mesh.cells.size());
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& c = mesh.cells[e];
        std::set<std::size_t> patch_cells, vertices;
        for (auto v : c.vertices)
            patch_cells.insert(touching[v].begin(), touching[v].end());
        for (auto other : patch_cells)
            vertices.insert(mesh.cells[other].vertices.begin(), mesh.cells[other].vertices.end());
        double h = 0;
        for (auto v : vertices)
            h = std::max(h, norm(mesh.vertices[v] - c.centroid));
        if (!(h > 0))
            return {std::nullopt, "zero-size quadratic patch"};
        std::vector<std::array<double, 10>> rows;
        for (auto v : vertices)
            rows.push_back(basis((mesh.vertices[v] - c.centroid) / h));
        for (std::size_t d = 0; d < field.components; ++d) {
            std::vector<double> values;
            for (auto v : vertices)
                values.push_back(field.nodal[field.components * v + d]);
            const auto fit = least_squares(rows, values);
            if (!fit)
                return {std::nullopt, fit.error};
            output[e][d] = {c.centroid, h, *fit.value};
        }
    }
    return {std::move(output), {}};
}
} // namespace chipcae::adapt::cutcell

namespace chipcae::adapt::cutcell {
double integrate_face_field(const Mesh& mesh,
                            const Face& face,
                            const Field& field,
                            std::size_t component) {
    const auto weights = face_weights(mesh, face);
    double integral = 0;
    for (std::size_t j = 0; j < face.vertices.size(); ++j)
        integral += weights[j] * field.nodal[field.components * face.vertices[j] + component];
    return integral;
}
} // namespace chipcae::adapt::cutcell
