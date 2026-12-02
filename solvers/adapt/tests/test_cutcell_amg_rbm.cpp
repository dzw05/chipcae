#include "chipcae/adapt/cutcell/amg.hpp"
#include "chipcae/adapt/cutcell/vem2.hpp"
#include "common.hpp"

#include <algorithm>
#include <numeric>
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        Geometry g;
        g.regions = {{1, {{{1, .2, .1}, .52}}}, {2, {}}};
        const std::array<std::vector<double>, 3> seed{{{0, .5, 1}, {0, .5, 1}, {0, .5, 1}}};
        auto bg = Background::create({}, seed, 10000);
        test::require(bool(bg), bg.error.c_str());
        const Request request{bg.value->leaves().front().id, Split::Octree};
        test::require(bool(bg.value->refine({&request, 1})), "RBM hanging fixture");
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        test::require(mesh.value->merged_count > 0, "RBM fixture exercises cut merges");
        k2::Problem p;
        p.materials = {{1, {1, 2, .25, 0}}, {2, {1, 5, .3, 0}}};
        p.delta_temperature.assign(mesh.value->cells.size(), 0);
        p.dirichlet = [](const Vec3& x, std::size_t) -> std::optional<double> {
            for (double a : x)
                if (std::abs(a) < 1e-12 || std::abs(a - 1) < 1e-12)
                    return 0;
            return std::nullopt;
        };
        // Obtain production cell operators. Below, all their rows/columns are
        // restored before essential elimination: this is the floating patch.
        const auto state = k2::solve_mechanics(*mesh.value, p);
        test::require(bool(state), state.error.c_str());
        const auto& s = *state.value;
        std::vector<Vec3> points;
        for (const auto& dof : s.dofs)
            points.push_back(dof.point);
        std::vector<std::size_t> indices(3 * points.size());
        std::iota(indices.begin(), indices.end(), 0);
        const auto modes = amg_space(points, indices, 3);
        double maximum = 0;
        for (const auto& mode : modes.modes) {
            std::vector<double> action(mode.size());
            for (std::size_t e = 0; e < mesh.value->cells.size(); ++e) {
                const auto& op = s.system->cells[e];
                const auto n = 3 * op.ids.size();
                std::vector<double> local(n), remainder(n);
                std::vector<long double> coefficients(30);
                for (std::size_t i = 0; i < n; ++i)
                    local[i] = mode[3 * op.ids[i / 3] + i % 3];
                for (std::size_t k = 0; k < 30; ++k)
                    for (std::size_t j = 0; j < n; ++j)
                        coefficients[k] += static_cast<long double>(op.projection(k, j)) * local[j];
                auto rigid = k2::basis_function(s, e, 0);
                for (std::size_t k = 0; k < 30; ++k)
                    rigid.coefficients[k / 10][k % 10] = static_cast<double>(coefficients[k]);
                for (std::size_t i = 0; i < n; ++i) {
                    long double r = local[i];
                    for (std::size_t k = 0; k < 30; ++k)
                        r -= op.polynomial_dofs(i, k) * coefficients[k];
                    remainder[i] = static_cast<double>(r);
                }
                const auto& material = p.materials.at(mesh.value->cells[e].material);
                for (std::size_t j = 0; j < n; ++j) {
                    const auto basis = k2::basis_function(s, e, j);
                    // Actual consistency bilinear form, including both materials.
                    double value = k2::integrate_cell(*mesh.value, e, [&](const Vec3& x) {
                        const auto sigma = stress(
                            material,
                            {rigid.gradient(x, 0), rigid.gradient(x, 1), rigid.gradient(x, 2)},
                            0);
                        const auto a = basis.gradient(x, 0), b = basis.gradient(x, 1),
                                   c = basis.gradient(x, 2);
                        return sigma[0] * a[0] + sigma[1] * b[1] + sigma[2] * c[2] +
                               sigma[3] * (a[1] + b[0]) + sigma[4] * (b[2] + c[1]) +
                               sigma[5] * (a[2] + c[0]);
                    });
                    // Actual dofi-dofi stabilization R^T R, not a zero-strain shortcut.
                    for (std::size_t i = 0; i < n; ++i) {
                        long double r = i == j ? 1 : 0;
                        for (std::size_t k = 0; k < 30; ++k)
                            r -= static_cast<long double>(op.polynomial_dofs(i, k)) *
                                 op.projection(k, j);
                        value += op.stabilization_scale * static_cast<double>(r) * remainder[i];
                    }
                    action[3 * op.ids[j / 3] + j % 3] += value;
                }
            }
            double defect = 0;
            for (double v : action)
                defect = std::max(defect, std::abs(v));
            maximum = std::max(maximum, defect);
            test::require(defect < 1e-11, "floating cut/merged/hanging P2 stiffness A*RBM=0");
        }
        std::cout << "floating_k2 cells=" << mesh.value->cells.size()
                  << " full_DOF=" << indices.size() << " merged=" << mesh.value->merged_count
                  << " six_mode_max_A_RBM=" << maximum << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
