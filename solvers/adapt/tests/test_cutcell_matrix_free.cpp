#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "common.hpp"
#include "cutcell_fine_operator.hpp"

#include <algorithm>
#include <iomanip>
#include <random>
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        Geometry g;
        g.regions = {{1, {{{1, .2, .1}, .73}}}, {2, {}}};
        const std::array<std::vector<double>, 3> seed{{{0, .5, 1}, {0, .5, 1}, {0, .5, 1}}};
        auto bg = Background::create({}, seed, 10000);
        test::require(bool(bg), bg.error.c_str());
        const Request request{bg.value->leaves().front().id, Split::Octree};
        test::require(bool(bg.value->refine({&request, 1})), "hanging fixture");
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        MechanicsProblem mp;
        mp.materials = {{1, {1, 2, .25, .1}}, {2, {3, 5, .25, .04}}};
        mp.dirichlet = rigid_constraints(*mesh.value);
        mp.delta_temperature.assign(mesh.value->cells.size(), 1);
        mp.temperature_gradient.assign(mesh.value->cells.size(), {.1, .2, .3});
        k2::Problem p;
        p.materials = mp.materials;
        p.delta_temperature = mp.delta_temperature;
        p.temperature_gradient = mp.temperature_gradient;
        p.dirichlet = [&](const Vec3& x, std::size_t d) { return mp.dirichlet(0, x, d); };
        using k2::detail::FineOperator;
        const auto assembled =
            k2::detail::solve_mechanics_with(*mesh.value, p, FineOperator::Assembled);
        test::require(bool(assembled), assembled.error.c_str());
        const auto packed =
            k2::detail::solve_mechanics_with(*mesh.value, p, FineOperator::CellPacked);
        test::require(bool(packed), packed.error.c_str());
        test::require(packed.value->system->matrix.values.empty(), "no fine CSR for CellPacked");
        std::mt19937 rng(12345);
        std::vector<double> x(assembled.value->free_dofs);
        for (auto& v : x)
            v = 2 * (double(rng()) / double(std::mt19937::max())) - 1;
        const auto ya = assembled.value->system->matrix.multiply(x);
        const auto yp = k2::detail::apply_cell_packed(*packed.value->system, x);
        test::require(bool(yp), yp.error.c_str());
        double error = 0, scale = 0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            error = std::max(error, std::abs(ya[i] - yp.value->at(i)));
            scale = std::max(scale, std::abs(ya[i]));
        }
        test::require(error / scale <= 1e-12, "packed matvec identity");
        chipcae::adapt::cutcell::Solution heat;
        heat.field.nodal.assign(mesh.value->vertices.size(), 1);
        const auto a = k2::quantities_state(*mesh.value, mp, heat, *assembled.value, 0, nullptr);
        const auto b = k2::quantities_state(*mesh.value, mp, heat, *packed.value, 0, nullptr);
        test::require(bool(a) && bool(b), "quadratic QoIs");
        for (std::size_t q = 1; q < 3; ++q) {
            const double relative =
                std::abs(a.value->value[q] - b.value->value[q]) /
                std::max(std::abs(a.value->value[q]), std::abs(b.value->value[q]));
            std::cout << std::setprecision(17) << "q=" << q << " relative=" << relative << '\n';
            test::require(relative <= 1e-9, "packed QoI identity");
        }
        const auto ia = assembled.value->iterations, ip = packed.value->iterations;
        test::require(std::max(ia, ip) - std::min(ia, ip) <= 2, "packed iteration agreement");
        std::vector<double> adjoint_load(packed.value->values.size());
        for (std::size_t i = 0; i < x.size(); ++i)
            adjoint_load[packed.value->system->free_indices[i]] = x[i];
        const auto dual = k2::solve_adjoint(*packed.value, adjoint_load);
        test::require(bool(dual), dual.error.c_str());
        test::require(dual.value->system == packed.value->system &&
                          dual.value->system->matrix.values.empty(),
                      "adjoint shares packed storage");
        test::require(dual.value->relative_residual <= 1.6e-12, "packed adjoint true residual");
        auto invalid = *packed.value->system;
        invalid.cells.pop_back();
        test::require(!k2::detail::apply_cell_packed(invalid, x),
                      "missing cell operator fails closed");
        invalid = *packed.value->system;
        invalid.cells.front().projection.entries.clear();
        test::require(!k2::detail::apply_cell_packed(invalid, x),
                      "malformed cell operator fails closed");
        test::require(!k2::detail::apply_cell_packed(*packed.value->system, {}),
                      "wrong x size fails closed");
        // Fully prescribed boundary traces leave only three cell-mean DOFs.
        // The auxiliary vertex space is empty, but the fine operator is SPD.
        Geometry cube;
        cube.regions = {{1, {}}};
        const std::array<std::vector<double>, 3> one_seed{{{0, 1}, {0, 1}, {0, 1}}};
        const auto one_bg = Background::create({}, one_seed, 100);
        test::require(bool(one_bg), one_bg.error.c_str());
        const auto one = build_mesh(*one_bg.value, cube);
        test::require(bool(one), one.error.c_str());
        p.delta_temperature.assign(1, 1);
        p.temperature_gradient.assign(1, {.1, .2, .3});
        p.dirichlet = [](const Vec3& point, std::size_t) -> std::optional<double> {
            for (double v : point)
                if (v == 0 || v == 1)
                    return 0.;
            return std::nullopt;
        };
        const auto one_a = k2::detail::solve_mechanics_with(*one.value, p, FineOperator::Assembled);
        const auto one_p =
            k2::detail::solve_mechanics_with(*one.value, p, FineOperator::CellPacked);
        test::require(bool(one_a), one_a.error.c_str());
        test::require(bool(one_p), one_p.error.c_str());
        test::require(one_p.value->free_dofs == 3, "cell-only free space");
        const auto one_r = k2::detail::solve_mechanics_recomputed(*one.value, p);
        test::require(bool(one_r), one_r.error.c_str());
        test::require(one_r.value->system->matrix.values.empty(), "on-demand has no fine CSR");
        for (std::size_t i = 0; i < one_a.value->values.size(); ++i)
            test::require(std::abs(one_a.value->values[i] - one_r.value->values[i]) < 1e-12,
                          "on-demand local stiffness equivalence");
        for (std::size_t i = 0; i < one_a.value->values.size(); ++i)
            test::require(std::abs(one_a.value->values[i] - one_p.value->values[i]) < 1e-12,
                          "cell-only operator equivalence");
        std::cout << "matvec_relative=" << error / scale << " iterations=" << ia << '/' << ip
                  << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
