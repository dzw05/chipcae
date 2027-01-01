#include "fvm_test_util.hpp"
#include "product_k2_stress.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <optional>
#include <utility>

namespace {
using namespace fvm_test;
namespace pf = chipcae::solvers::fem::product;

// Same transfer, patch and true residual gates as test_thermoelastic.cpp.
constexpr double kTransferDoor = 2e-11, kPatchDoor = 2e-8, kResidualDoor = 1e-7;
constexpr double kAlpha = .01;

struct Fixture {
    fv::FvGrid grid;
    fv::ThermalResult field;
    pf::Problem problem;
};

// Synthetic cell and face averages of T(x) = T0 + slope * (x - 1/2).
Fixture fixture(double reference, double slope) {
    const auto arrays = boxes({{0, .5, 1}, {0, 1}, {0, 1}});
    Fixture test;
    test.grid = take(fv::build_grid(arrays), "two thermal CVs");
    auto& p = test.problem;
    p.reference_temperature = reference;
    p.preconditioner = "gamg";
    p.heat_capacity.assign(test.grid.cv_volume.size(), 1);
    for (std::size_t cv = 0; cv < test.grid.cv_volume.size(); ++cv) {
        const auto e = static_cast<std::size_t>(test.grid.cv_elem[cv]);
        const auto a = vertex(arrays, e, 0), b = vertex(arrays, e, 6);
        pf::Cell cell;
        cell.kind = pf::Kind::Prism2;
        cell.footprint = {{a[0], 0}, {b[0], 0}, {b[0], 1}, {a[0], 1}};
        cell.z1 = 1;
        cell.eta = 1;
        cell.source_cv = cv;
        cell.parent_elem_gid = arrays.elem_gid[e];
        cell.material = {2, .2, kAlpha};
        p.cells.push_back(cell);
        test.field.T_cell.push_back(reference + slope * (test.grid.cv_centroid[cv][0] - .5));
    }
    for (const auto& face : test.grid.faces)
        test.field.T_face.push_back(reference + slope * (face.centroid[0] - .5));
    // 3-2-1 supports remove rigid motion without opposing the free expansion.
    p.essential = [](const pf::Point& x, std::size_t d) -> std::optional<double> {
        if (x == pf::Point{0, 0, 0} || (x == pf::Point{1, 0, 0} && d > 0) ||
            (x == pf::Point{0, 1, 0} && d == 2))
            return 0;
        return std::nullopt;
    };
    return test;
}

void check_field(double reference, double slope, bool unloaded) {
    const auto test = fixture(reference, slope);
    const auto& p = test.problem;
    const auto r = take(pf::solve(test.grid, test.field, p), "thermoelastic solve");
    require(r.free_dofs > 0 && r.zero_rhs == unloaded, "thermal load on free DOFs");
    if (unloaded) {
        near(r.rhs_norm, 0, 0, 0, "zero RHS");
        for (double u : r.displacement)
            near(u, 0, 0, 0, "zero displacement");
    } else {
        require(r.reason > 0 && r.rhs_norm > 0, "converged nonzero mechanical solve");
    }
    require(r.residual_norm <= kResidualDoor * r.rhs_norm, "true residual");
    const auto gradients = take(pf::internal::k2_projected_gradients(p, r), "strain recovery");
    require(gradients.size() == p.cells.size() && !r.temperature_points.empty(),
            "nonempty quadrature and complete recovery");

    // u = alpha * (DeltaT * X - slope * |X|^2 * e_x / 2) satisfies the supports.
    // Its symmetric gradient is alpha * DeltaT * I, hence zero elastic stress.
    double max_delta_error = 0, max_strain_error = 0;
    for (std::size_t q = 0; q < r.temperature_points.size(); ++q) {
        const auto& point = r.temperature_points[q];
        const auto& x = point.position;
        const double rise = slope * (x[0] - .5);
        near(r.temperature.at(q), reference + rise, kTransferDoor, 0, "absolute K");
        near(r.temperature_delta.at(q), rise, unloaded ? 0 : kTransferDoor, 0, "signed rise");
        max_delta_error = std::max(max_delta_error, std::abs(r.temperature_delta[q] - rise));
        // One prism per CV in this fixture, in CV order.
        const auto& g = gradients.at(point.cv);
        const auto derivative = [&](std::size_t i, std::size_t j) {
            const auto& a = g.grad[i][j];
            double value = a[0];
            for (std::size_t d = 0; d < 3; ++d)
                value += a[d + 1] * (x[d] - g.center[d]) / g.scale;
            return value;
        };
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = i; j < 3; ++j) {
                const double strain = .5 * (derivative(i, j) + derivative(j, i));
                const double expected = i == j ? kAlpha * rise : 0;
                near(strain, expected, unloaded ? 0 : kPatchDoor, 0, "strain tensor");
                max_strain_error = std::max(max_strain_error, std::abs(strain - expected));
            }
    }
    std::cout << std::setprecision(15)
              << "Problem.reference_temperature T_ref_K=" << p.reference_temperature
              << " T_K[0]=" << r.temperature.front()
              << " delta_K[0]=" << r.temperature_delta.front()
              << " T_minus_delta_K[0]=" << r.temperature.front() - r.temperature_delta.front()
              << " points=" << r.temperature_points.size() << " rhs_norm=" << r.rhs_norm
              << " residual_norm=" << r.residual_norm << " max_delta_error_K=" << max_delta_error
              << " max_strain_error=" << max_strain_error << '\n';
}

void reject_misordered_rows() {
    auto test = fixture(311.25, 4);
    auto& p = test.problem;
    auto r = take(pf::solve(test.grid, test.field, p), "ordered solve");
    take(pf::internal::k2_projected_gradients(p, r), "ordered recovery");

    // Swap the source temperature indices while preserving total coverage.
    std::swap(p.cells.at(0).source_cv, p.cells.at(1).source_cv);
    const auto bad = pf::solve(test.grid, test.field, p);
    rejected(bad, "swapped CV bindings", "first moment");
    std::cout << bad.error().path << " " << bad.error().reason << '\n';
    std::swap(p.cells[0].source_cv, p.cells[1].source_cv);

    auto missing = r;
    missing.temperature_points.pop_back();
    rejected(pf::internal::k2_projected_gradients(p, missing),
             "missing quadrature row",
             "temperature point count");
    auto wrong_cv = r;
    wrong_cv.temperature_points.front().cv = p.cells[1].source_cv;
    rejected(
        pf::internal::k2_projected_gradients(p, wrong_cv), "wrong source CV", "quadrature order");

    // Exchange complete temperature rows within one CV, keeping lengths, IDs
    // and both temperature arrays mutually consistent.
    const auto& points = r.temperature_points;
    const auto other = std::find_if(points.begin(), points.end(), [&](const auto& pt) {
        return pt.cv == points.front().cv &&
               std::abs(pt.position[0] - points.front().position[0]) > kTransferDoor;
    });
    require(other != points.end(), "distinct integration points in one CV");
    const auto q = static_cast<std::size_t>(other - points.begin());
    std::swap(r.temperature_points[0], r.temperature_points[q]);
    std::swap(r.temperature[0], r.temperature[q]);
    std::swap(r.temperature_delta[0], r.temperature_delta[q]);
    const auto recovered = pf::internal::k2_projected_gradients(p, r);
    rejected(recovered, "swapped quadrature rows", "quadrature order");
    std::cout << recovered.error().path << " " << recovered.error().reason << '\n';
}
} // namespace

int main(int argc, char** argv) {
    fvm_test::PetscSession petsc(argc, argv);
    fvm_test::Suite suite;
    suite.run("stress-free reference", [] { check_field(298.15, 0, true); });
    suite.run("signed affine rise and analytic strain", [] { check_field(311.25, 4, false); });
    suite.run("reject misordered temperature rows", reject_misordered_rows);
    return suite.finish();
}
