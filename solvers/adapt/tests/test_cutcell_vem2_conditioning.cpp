#include "chipcae/adapt/cutcell/vem2.hpp"
#include "common.hpp"

#include <algorithm>
#include <iomanip>
using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
namespace {
double condition(Matrix a) {
    const auto n = a.rows;
    for (unsigned sweep = 0; sweep < 100; ++sweep) {
        for (std::size_t p = 0; p < n; ++p)
            for (std::size_t q = p + 1; q < n; ++q) {
                const double b = a(p, q);
                if (std::abs(b) <= 1e-16 * std::sqrt(a(p, p) * a(q, q)))
                    continue;
                const double tau = (a(q, q) - a(p, p)) / (2 * b);
                const double t = std::copysign(1., tau) / (std::abs(tau) + std::hypot(1., tau));
                const double c = 1 / std::hypot(1., t), sn = t * c;
                a(p, p) -= t * b;
                a(q, q) += t * b;
                a(p, q) = a(q, p) = 0;
                for (std::size_t k = 0; k < n; ++k)
                    if (k != p && k != q) {
                        const double x = a(k, p), y = a(k, q);
                        a(k, p) = a(p, k) = c * x - sn * y;
                        a(k, q) = a(q, k) = sn * x + c * y;
                    }
            }
    }
    double lower = a(0, 0), upper = lower;
    for (std::size_t i = 0; i < n; ++i) {
        lower = std::min(lower, a(i, i));
        upper = std::max(upper, a(i, i));
    }
    return upper / lower;
}
std::array<double, 2> gram_conditions(const Mesh& mesh, const k2::Polynomial& prototype) {
    Matrix g(9, 9), orthogonal(9, 9);
    std::array<k2::Polynomial, 9> basis;
    for (std::size_t i = 0; i < 9; ++i) {
        basis[i] = prototype;
        basis[i].coefficients[0].fill(0);
        basis[i].coefficients[0][i + 1] = 1;
    }
    for (std::size_t i = 0; i < 9; ++i)
        for (std::size_t j = 0; j < 9; ++j)
            g(i, j) = k2::integrate_cell(mesh, 0, [&](const Vec3& x) {
                return dot(basis[i].gradient(x), basis[j].gradient(x));
            });
    for (std::size_t i = 0; i < 9; ++i)
        for (std::size_t j = 0; j < 9; ++j)
            orthogonal(i, j) = g(i, j) / std::sqrt(g(i, i) * g(j, j));
    return {condition(g), condition(orthogonal)};
}
double defect(const k2::CellOperator& op) {
    double maximum = 0;
    for (std::size_t i = 0; i < op.projection.rows; ++i)
        for (std::size_t j = 0; j < op.polynomial_dofs.cols; ++j) {
            long double sum = 0;
            for (std::size_t k = 0; k < op.projection.cols; ++k)
                sum += static_cast<long double>(op.projection(i, k)) * op.polynomial_dofs(k, j);
            maximum = std::max(maximum, std::abs(static_cast<double>(sum) - (i == j ? 1. : 0.)));
        }
    return maximum;
}
} // namespace
int main() {
    try {
        bool reproduced = true;
        std::cout << std::setprecision(17);
        for (double aspect : {1., 100., 1000.}) {
            Geometry g;
            g.domain.upper = {1, 1, 1 / aspect};
            g.regions = {{1, {}}};
            const std::array<std::vector<double>, 3> seed{{{0, 1}, {0, 1}, {0, 1 / aspect}}};
            const auto bg = Background::create(g.domain, seed, 100);
            test::require(bool(bg), bg.error.c_str());
            const auto mesh = build_mesh(*bg.value, g);
            test::require(bool(mesh), mesh.error.c_str());
            k2::Problem p;
            p.materials = {{1, {1, 2, .25, .1}}};
            p.dirichlet = [](const Vec3&, std::size_t) { return std::optional<double>{0.}; };
            p.delta_temperature.resize(1);
            const auto heat = k2::solve_heat(*mesh.value, p);
            test::require(bool(heat), heat.error.c_str());
            const auto mechanics = k2::solve_mechanics(*mesh.value, p);
            test::require(bool(mechanics), mechanics.error.c_str());
            const double scalar = defect(heat.value->system->cells[0]);
            const double elastic = defect(mechanics.value->system->cells[0]);
            const auto cond = gram_conditions(*mesh.value, heat.value->cells[0]);
            std::cout << "conditioning aspect=" << aspect << " G_cond2=" << cond[0]
                      << " H1_orthonormal_cond2=" << cond[1] << " scalar_PiP2=" << scalar
                      << " elastic_PiP2=" << elastic << '\n';
            reproduced = reproduced && scalar <= 1e-12 && elastic <= 1e-12;
        }
        test::require(reproduced, "all P2 monomials must reproduce within 1e-12 on thin cells");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
