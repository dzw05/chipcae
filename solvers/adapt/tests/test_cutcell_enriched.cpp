#include "chipcae/adapt/cutcell/indicators.hpp"
#include "common.hpp"
using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        Geometry g;
        g.regions = {{1, {}}};
        const std::array<std::vector<double>, 3> seed{{{0, 1}, {0, 1}, {0, 1}}};
        const auto bg = Background::create({}, seed, 100);
        test::require(bool(bg), bg.error.c_str());
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        // Analytic MMS u=x(1-x)y(1-y)z(1-z), maximum=1/64.
        // The coarse space has only homogeneous boundary nodes. Its dual
        // cannot see any interior source; the enriched dual must see it.
        HeatProblem p;
        p.materials = {{1, {1, 1, .3, 0}}};
        p.dirichlet = [](std::size_t, const Vec3& x, std::size_t) -> std::optional<double> {
            for (double v : x)
                if (std::abs(v) < 1e-12 || std::abs(v - 1) < 1e-12)
                    return 0;
            return std::nullopt;
        };
        p.source = [](const Vec3& x, int) {
            const double a = x[0] * (1 - x[0]), b = x[1] * (1 - x[1]), c = x[2] * (1 - x[2]);
            return 2 * (a * b + b * c + a * c);
        };
        const auto s = solve_heat(*mesh.value, p);
        test::require(bool(s), s.error.c_str());
        const auto goal = enriched_heat_max(*mesh.value, p, *s.value);
        test::require(bool(goal), goal.error.c_str());
        test::require(goal.value->estimate.eta > 0 && std::isfinite(goal.value->estimate.eta),
                      "enriched dual must detect the interior MMS source");
        test::require(goal.value->fine_free_dofs > s.value->free_dofs.size(),
                      "dual must actually use a richer discrete space");
        test::require(goal.value->weight_norm > 0, "enriched weight must not vanish");
        test::close(goal.value->estimate.eta,
                    std::abs(goal.value->residual_pairing + goal.value->coarse_consistency +
                             goal.value->transfer_correction + goal.value->data_oscillation),
                    "parent aggregation conserves the complete DWR residual identity");
        // Affine harmonic patch: all estimator contributions remain roundoff.
        p.source = {};
        p.dirichlet = [](std::size_t, const Vec3& x, std::size_t) -> std::optional<double> {
            for (double v : x)
                if (std::abs(v) < 1e-12 || std::abs(v - 1) < 1e-12)
                    return 1 + x[0] + 2 * x[1] + 3 * x[2];
            return std::nullopt;
        };
        const auto affine = solve_heat(*mesh.value, p);
        test::require(bool(affine), affine.error.c_str());
        const auto patch = enriched_heat_max(*mesh.value, p, *affine.value);
        test::require(bool(patch), patch.error.c_str());
        test::require(patch.value->estimate.eta < 1e-10, "affine enriched DWR patch");
        Solution displacement;
        displacement.projection = affine.value->projection;
        displacement.field = project_field(*mesh.value,
                                           displacement.projection,
                                           std::vector<double>(3 * mesh.value->vertices.size()),
                                           3);
        MechanicsProblem mechanics;
        mechanics.materials = p.materials;
        mechanics.delta_temperature.resize(mesh.value->cells.size());
        const auto qoi = quantities(*mesh.value, p, mechanics, *affine.value, displacement, 0);
        test::require(bool(qoi), qoi.error.c_str());
        // Unique maximiser of 1+x+2y+3z is (1,1,1); its derivative is a point load.
        for (std::size_t v = 0; v < mesh.value->vertices.size(); ++v) {
            const bool maximum = norm(mesh.value->vertices[v] - Vec3{1, 1, 1}) < 1e-12;
            test::close(qoi.value->derivative[0][v],
                        maximum ? 1 : 0,
                        "temperature adjoint differentiates the reported maximum");
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
