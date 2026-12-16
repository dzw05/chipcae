#include "../../../solvers/fem/src/product_k2_stress.hpp"
#include "chipcae/adapt/stop.hpp"
#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "chipcae/solvers/fvm/thermal.hpp"
#include "fvm_test_util.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <petscksp.h>

namespace chipcae::solvers::fem::product::internal {
mesh::Expected<Result> solve_observed(const fvm::FvGrid&,
                                      const fvm::ThermalResult&,
                                      const Problem&,
                                      const std::function<void(bool, Mat, ::Vec, ::Vec, KSP)>&);
} // namespace chipcae::solvers::fem::product::internal

using namespace fvm_test;
namespace pf = chipcae::solvers::fem::product;
namespace {
constexpr double kPatchDoor = 2e-8, kResidualDoor = 1e-7, kTransferDoor = 2e-11;
constexpr double kTinyLoad = 1e-200;
constexpr double kYoung = 2, kPoisson = .2, kAlpha = .01, kRise = 3;
constexpr std::size_t kDofBudget = 4000;
pf::Cell cell(pf::Kind kind, double x0, double x1, std::size_t cv) {
    pf::Cell c;
    c.kind = kind;
    c.source_cv = cv;
    c.material = {kYoung, kPoisson, kAlpha};
    c.footprint = {{x0, 0}, {x1, 0}, {x1, 1}, {x0, 1}};
    c.z0 = 0;
    c.z1 = 1;
    c.eta = 1;
    return c;
}
void patch(pf::Kind kind, const std::string& pc = "gamg") {
    auto arrays = cube(2);
    auto grid = take(fv::build_grid(arrays), "FV grid");
    fv::ThermalProblem heat;
    heat.k.assign(grid.cv_volume.size(), {1, 1, 1});
    heat.q_vol.assign(grid.cv_volume.size(), 0);
    heat.T_ref = 0;
    heat.rtol = kTransferDoor;
    for (std::size_t f = 0; f < grid.faces.size(); ++f)
        if (grid.faces[f].hi < 0) {
            fv::ThermalBc bc{};
            bc.kind = fv::ThermalBc::Kind::Dirichlet;
            bc.target = "layer:solid";
            bc.T = kRise;
            bc.face = f;
            heat.bcs.push_back(bc);
        }
    const auto thermal =
        take(fv::solve_thermal(grid, arrays, heat, chipcae::Communicator::world()), "heat solve");
    pf::Problem p;
    p.preconditioner = pc;
    p.reference_temperature = 0;
    p.heat_capacity.assign(grid.cv_volume.size(), 1);
    for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
        const auto e = static_cast<std::size_t>(grid.cv_elem[cv]);
        const auto lo = vertex(arrays, e, 0), hi = vertex(arrays, e, 6);
        auto c = cell(lo[0] < .5 ? pf::Kind::Hex27 : kind, lo[0], hi[0], cv);
        c.footprint = {{lo[0], lo[1]}, {hi[0], lo[1]}, {hi[0], hi[1]}, {lo[0], hi[1]}};
        c.z0 = lo[2];
        c.z1 = hi[2];
        p.cells.push_back(c);
    }
    p.essential = [](const pf::Point& x, std::size_t d) -> std::optional<double> {
        // All exterior boundary values, with free interior nodes. Analytic
        // stress-free thermal dilation u=alpha*DeltaT*x.
        if (x[0] == 0 || x[0] == 1 || x[1] == 0 || x[1] == 1 || x[2] == 0 || x[2] == 1)
            return kAlpha * kRise * x[d];
        return std::nullopt;
    };
    auto result = take(pf::solve(grid, thermal, p), "product thermoelastic solve");
    require(result.displacement.size() < kDofBudget, "modest product MMS DOFs");
    require(result.pc_used == pc || result.zero_rhs, "explicit PC observation");
    require(result.zero_rhs || result.reason > 0, "positive KSP reason");
    require(result.residual_norm <= kResidualDoor * result.rhs_norm,
            "R5 multiplicative true residual");
    double error = 0;
    for (std::size_t n = 0; n < result.nodes.size(); ++n)
        for (std::size_t d = 0; d < 3; ++d)
            error = std::max(
                error,
                std::abs(result.displacement[3 * n + d] - kAlpha * kRise * result.nodes[n][d]));
    require(error <= kPatchDoor, "analytic thermal dilation at point/mean DOFs");
    std::cout << "product patch order=" << static_cast<int>(kind) << " error=" << error << '\n';
    auto zero = p;
    for (auto& c : zero.cells)
        c.material.alpha = 0;
    zero.essential = [](const pf::Point& x, std::size_t) -> std::optional<double> {
        if (x[0] == 0 || x[0] == 1 || x[1] == 0 || x[1] == 1 || x[2] == 0 || x[2] == 1)
            return 0;
        return std::nullopt;
    };
    auto unloaded = take(pf::solve(grid, thermal, zero), "entry-wise zero product RHS");
    require(unloaded.zero_rhs && unloaded.pc_used == "none" && unloaded.residual_norm == 0 &&
                unloaded.rhs_norm == 0,
            "exact zero RHS branch");
    for (auto value : unloaded.displacement)
        require(value == 0, "zero-RHS free displacement must be strictly zero");
    zero.body = [](const pf::Point&) -> pf::Point { return {kTinyLoad, 0, 0}; };
    const auto tiny = pf::solve(grid, thermal, zero);
    require(!tiny || (!tiny.value().zero_rhs && tiny.value().reason > 0 &&
                      tiny.value().residual_norm <= kResidualDoor * tiny.value().rhs_norm),
            "tiny nonzero RHS cannot pass as zero or by an absolute residual floor");
    auto hanging = p;
    auto it = std::find_if(
        hanging.cells.begin(), hanging.cells.end(), [&](const auto& c) { return c.kind == kind; });
    auto second = *it;
    const auto middle = (it->footprint[0][1] + it->footprint[2][1]) / 2;
    it->footprint[2][1] = middle;
    it->footprint[3][1] = middle;
    second.footprint[0][1] = middle;
    second.footprint[1][1] = middle;
    hanging.cells.push_back(second);
    const auto hanging_result = pf::solve(grid, thermal, hanging);
    require(!hanging_result, "nonmatching hanging faces fail closed");
    auto near = p;
    auto near_cell = std::find_if(
        near.cells.begin(), near.cells.end(), [&](const auto& c) { return c.kind == kind; });
    near_cell->footprint[0][0] = std::nextafter(near_cell->footprint[0][0], 1.0);
    require(!pf::solve(grid, thermal, near), "one-ulp interface cannot silently crack");
    p.preconditioner.reset();
    require(!pf::solve(grid, thermal, p), "no implicit product PC");
    p.preconditioner = "direct";
    require(!pf::solve(grid, thermal, p), "no direct fallback");
    p.preconditioner = "pmg_colagg";
    const auto colagg = pf::solve(grid, thermal, p);
    require(!colagg && colagg.error().path == "vem/solver" &&
                colagg.error().reason.find("pmg_colagg unsupported: ") != std::string::npos &&
                colagg.error().reason.find("exactly six") != std::string::npos,
            "colagg with exterior essential DOFs must preserve component rejection");
}
// This fixture catches rejection of an explicitly supported product PC,
// incorrect node/column maps, residual reporting, and silent PC substitution.
void colagg_product() {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "colagg FV grid");
    fv::ThermalResult thermal;
    thermal.T_cell.assign(grid.cv_volume.size(), kRise);
    thermal.T_face.assign(grid.faces.size(), kRise);
    pf::Problem p;
    p.preconditioner = "pmg_colagg";
    p.heat_capacity.assign(grid.cv_volume.size(), 1);
    for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
        const auto e = static_cast<std::size_t>(grid.cv_elem[cv]);
        const auto lo = vertex(arrays, e, 0), hi = vertex(arrays, e, 6);
        auto c = cell(pf::Kind::Hex27, lo[0], hi[0], cv);
        c.footprint = {{lo[0], lo[1]}, {hi[0], lo[1]}, {hi[0], hi[1]}, {lo[0], hi[1]}};
        c.z0 = lo[2];
        c.z1 = hi[2];
        p.cells.push_back(c);
    }
    p.essential = [](const pf::Point& x, std::size_t d) -> std::optional<double> {
        const auto at = [&](pf::Point a) {
            return std::hypot(x[0] - a[0], x[1] - a[1], x[2] - a[2]) <= 1e-14;
        };
        if (at({0, 0, 0}) || (at({1, 0, 0}) && d > 0) || (at({0, 1, 0}) && d == 2))
            return 0;
        return std::nullopt;
    };
    bool observed = false;
    long double independent_relative = 1;
    auto result = take(
        pf::internal::solve_observed(
            grid,
            thermal,
            p,
            [&](bool assembled, Mat matrix, ::Vec rhs, ::Vec solution, KSP ksp) {
                if (assembled)
                    return;
                observed = true;
                PC pc{};
                const char* type{};
                PetscInt levels{}, rows{};
                require(KSPGetPC(ksp, &pc) == 0 && PCGetType(pc, &type) == 0 && type &&
                            std::string(type) == PCMG && PCMGGetLevels(pc, &levels) == 0 &&
                            levels == 2,
                        "actual product KSP uses two-level PCMG");
                require(MatGetSize(matrix, &rows, nullptr) == 0, "observed matrix size");
                const PetscScalar *b{}, *u{};
                require(VecGetArrayRead(rhs, &b) == 0 && VecGetArrayRead(solution, &u) == 0,
                        "observed solve arrays");
                long double residual = 0, bnorm = 0;
                for (PetscInt row = 0; row < rows; ++row) {
                    PetscInt count{};
                    const PetscInt* columns{};
                    const PetscScalar* values{};
                    require(MatGetRow(matrix, row, &count, &columns, &values) == 0,
                            "independent residual row");
                    long double r = -PetscRealPart(b[row]);
                    for (PetscInt j = 0; j < count; ++j)
                        r += static_cast<long double>(PetscRealPart(values[j])) *
                             PetscRealPart(u[columns[j]]);
                    residual = std::hypot(residual, r);
                    bnorm = std::hypot(bnorm, static_cast<long double>(PetscRealPart(b[row])));
                    require(MatRestoreRow(matrix, row, &count, &columns, &values) == 0,
                            "restore residual row");
                }
                require(VecRestoreArrayRead(rhs, &b) == 0 && VecRestoreArrayRead(solution, &u) == 0,
                        "restore observed arrays");
                require(bnorm > 0, "nonzero analytic thermal load");
                independent_relative = residual / bnorm;
            }),
        "explicit colagg Hex27 product solve");
    require(observed && independent_relative <= 1e-12L,
            "independent row-wise true residual <= 1e-12");
    require(result.reason > 0 && result.iterations <= 500 && result.pc_requested == "pmg_colagg" &&
                result.pc_used == "pmg_colagg",
            "explicit colagg converges without substitution");
    require(result.residual_norm <= 1e-12 * result.rhs_norm,
            "product free-DOF true residual <= 1e-12");
    double error = 0;
    for (std::size_t n = 0; n < result.nodes.size(); ++n)
        for (std::size_t d = 0; d < 3; ++d)
            error = std::max(
                error,
                std::abs(result.displacement[3 * n + d] - kAlpha * kRise * result.nodes[n][d]));
    require(error <= kPatchDoor, "colagg analytic stress-free dilation");
    std::cout << std::setprecision(17) << "product colagg iterations=" << result.iterations
              << " true_relative=" << result.residual_norm / result.rhs_norm
              << " independent_relative=" << independent_relative << " error=" << error << '\n';
    // A successful component record cannot authorize a different live PC or level count.
    std::array<bool, 2> live_pc_rejected{};
    for (std::size_t i = 0; i < live_pc_rejected.size(); ++i) {
        bool changed = false;
        const auto wrong_pc = pf::internal::solve_observed(
            grid, thermal, p, [&](bool assembled, Mat, ::Vec, ::Vec, KSP ksp) {
                if (assembled)
                    return;
                PC pc{};
                require(KSPGetPC(ksp, &pc) == 0 && PCSetType(pc, PCNONE) == 0,
                        "replace solved component PC");
                if (i == 1)
                    require(PCSetType(pc, PCMG) == 0 && PCMGSetLevels(pc, 3, nullptr) == 0,
                            "replace solved component hierarchy with three levels");
                changed = true;
            });
        require(changed, "live PC rejection exercises post-solve state");
        live_pc_rejected[i] = !wrong_pc && wrong_pc.error().path == "vem/solver" &&
                              wrong_pc.error().reason == "pmg_colagg: live PC is not 2-level PCMG";
    }
    require(live_pc_rejected[0], "non-PCMG live PC fails closed without a Result");
    require(live_pc_rejected[1], "three-level live PCMG fails closed without a Result");
    // Change the solved vector after the component has reported convergence.
    // The product must measure the returned vector rather than reuse that report.
    // The PETSc vector aliases the storage used by the subsequent MFEM residual and R5 gate.
    constexpr double perturbation = 1e-9;
    const auto perturbed =
        take(pf::internal::solve_observed(grid,
                                          thermal,
                                          p,
                                          [](bool assembled, Mat, ::Vec, ::Vec solution, KSP) {
                                              if (!assembled)
                                                  require(VecScale(solution, 1 + perturbation) == 0,
                                                          "perturb solved vector");
                                          }),
             "colagg product independently measures perturbed solution");
    require(std::abs(perturbed.residual_norm / perturbed.rhs_norm - perturbation) <= 1e-12,
            "reported product residual follows the returned solution, not component residual");
    const auto rejected = pf::internal::solve_observed(
        grid, thermal, p, [](bool assembled, Mat, ::Vec, ::Vec solution, KSP) {
            if (!assembled)
                require(VecScale(solution, 1 + 1e-6) == 0, "perturb solution beyond product gate");
        });
    require(!rejected && rejected.error().path == "vem/solver" &&
                rejected.error().reason.find("true residual failed multiplicative R5 gate") !=
                    std::string::npos,
            "independent product residual rejects a solution above the unchanged R5 gate");
    auto zero = p;
    for (auto& c : zero.cells)
        c.material.alpha = 0;
    const auto unloaded = take(pf::solve(grid, thermal, zero), "colagg zero RHS");
    require(unloaded.zero_rhs && unloaded.pc_used == "none" && unloaded.iterations == 0,
            "zero RHS keeps the existing no-PC behavior");
    auto invalid = p;
    invalid.preconditioner = "invalid";
    require(!pf::solve(grid, thermal, invalid), "illegal product PC fails closed");

    // A linear prism has only two nodes per column. Pinning its bottom
    // node leaves fewer than two fully free nodes in that column.
    const auto thin_arrays = cube(1);
    const auto thin_grid = take(fv::build_grid(thin_arrays), "thin column FV grid");
    auto thin = p;
    thin.cells = {cell(pf::Kind::Prism1, 0, 1, 0)};
    thin.heat_capacity = {1};
    fv::ThermalResult thin_thermal;
    thin_thermal.T_cell = {kRise};
    thin_thermal.T_face.assign(thin_grid.faces.size(), kRise);
    const auto unsupported = pf::solve(thin_grid, thin_thermal, thin);
    require(!unsupported && unsupported.error().path == "vem/solver" &&
                unsupported.error().reason.find("pmg_colagg unsupported: ") != std::string::npos &&
                unsupported.error().reason.find("insufficient fully free-node support") !=
                    std::string::npos,
            "insufficient column support fails closed with component reason");
}
void floating_body() {
    auto arrays = boxes({{0, 1, 2, 3}, {0, 1}, {0, 1}});
    arrays.hex.erase(arrays.hex.begin() + 8, arrays.hex.begin() + 16);
    arrays.attribute.erase(arrays.attribute.begin() + 1);
    arrays.elem_gid.erase(arrays.elem_gid.begin() + 1);
    arrays.partitioning.erase(arrays.partitioning.begin() + 1);
    const auto grid = take(fv::build_grid(arrays), "two disconnected production bodies");
    fv::ThermalResult thermal;
    thermal.T_cell.assign(grid.cv_volume.size(), 0);
    thermal.T_face.assign(grid.faces.size(), 0);
    pf::Problem problem;
    problem.preconditioner = "gamg";
    problem.heat_capacity.assign(grid.cv_volume.size(), 1);
    for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
        const auto lo = vertex(arrays, static_cast<std::size_t>(grid.cv_elem[cv]), 0),
                   hi = vertex(arrays, static_cast<std::size_t>(grid.cv_elem[cv]), 6);
        auto c = cell(pf::Kind::Hex27, lo[0], hi[0], cv);
        c.material.alpha = 0;
        problem.cells.push_back(c);
    }
    problem.essential = [](const pf::Point& x, std::size_t) -> std::optional<double> {
        if (x[0] < 2)
            return 0;
        return std::nullopt;
    };
    const auto result = pf::solve(grid, thermal, problem);
    require(!result && result.error().path == "vem/constraints",
            "zero RHS cannot certify a floating disconnected body");
}

constexpr double kAbsoluteReference = 298.15;
struct ThermalDeltaCase {
    fv::FvGrid grid;
    fv::ThermalResult thermal;
    pf::Problem problem;
};
ThermalDeltaCase thermal_delta_case(pf::Kind kind, bool mixed, bool tensor, bool board = false) {
    // Nonbinary cell measures and capacity expose conservative-mapping roundoff at T_ref.
    const auto arrays =
        boxes(board ? TestAxes{{0, .1, .3, .6, 1}, {0, .2, .45, .7, 1}, {0, .13, .37}}
                    : TestAxes{{0, .3, 1}, {0, .4, 1}, {0, .13, .37}},
              true);
    ThermalDeltaCase test;
    test.grid = take(fv::build_grid(arrays), "temperature-rise FV grid");
    auto& p = test.problem;
    p.reference_temperature = kAbsoluteReference;
    p.preconditioner = board ? "pmg_colagg" : "gamg";
    for (std::size_t cv = 0; cv < test.grid.cv_volume.size(); ++cv) {
        const auto e = static_cast<std::size_t>(test.grid.cv_elem[cv]);
        const auto lo = vertex(arrays, e, 0), hi = vertex(arrays, e, 6);
        auto c = cell(mixed && lo[0] < .3 ? pf::Kind::Hex27 : kind, lo[0], hi[0], cv);
        c.footprint = {{lo[0], lo[1]}, {hi[0], lo[1]}, {hi[0], hi[1]}, {lo[0], hi[1]}};
        c.z0 = lo[2];
        c.z1 = hi[2];
        if (tensor) {
            // SPD orthotropic stiffness with nonzero thermal expansion in all axes.
            std::array<double, 36> C{};
            C[0] = 2;
            C[7] = 3;
            C[14] = 4;
            C[21] = .8;
            C[28] = 1;
            C[35] = 1.2;
            C[1] = C[6] = C[2] = C[12] = C[8] = C[13] = .3;
            c.material.C = C;
            c.material.alpha3 = {kAlpha, kAlpha, kAlpha};
        }
        p.cells.push_back(c);
        p.heat_capacity.push_back(1.85);
    }
    p.essential = [](const pf::Point& x, std::size_t d) -> std::optional<double> {
        // Rigid 3-2-1 supports leave all thermal dilation modes free.
        if (x == pf::Point{0, 0, 0} || (x == pf::Point{1, 0, 0} && d > 0) ||
            (x == pf::Point{0, 1, 0} && d == 2))
            return 0;
        return std::nullopt;
    };
    test.thermal.T_cell.assign(test.grid.cv_volume.size(), kAbsoluteReference);
    test.thermal.T_face.assign(test.grid.faces.size(), kAbsoluteReference);
    return test;
}

void absolute_temperature_bits(const ThermalDeltaCase& test, const pf::Result& result) {
    const auto expected = take(fv::map_temperature(test.grid,
                                                   test.thermal.T_cell,
                                                   test.thermal.T_face,
                                                   test.problem.heat_capacity,
                                                   result.temperature_points),
                               "independent absolute-temperature mapping");
    require(!expected.empty() && result.temperature.size() == expected.size(),
            "absolute quadrature temperature count");
    for (std::size_t q = 0; q < expected.size(); ++q)
        require(std::bit_cast<std::uint64_t>(result.temperature[q]) ==
                    std::bit_cast<std::uint64_t>(expected[q]),
                "absolute quadrature temperature IEEE bits preserved at " + std::to_string(q));
}

void zero_temperature_rise(pf::Kind kind, bool mixed, bool tensor, bool board = false) {
    const auto test = thermal_delta_case(kind, mixed, tensor, board);
    const auto start = std::chrono::steady_clock::now();
    const auto result = take(pf::solve(test.grid, test.thermal, test.problem), "zero-rise solve");
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    absolute_temperature_bits(test, result);
    const auto [tmin, tmax] =
        std::minmax_element(result.temperature.begin(), result.temperature.end());
    std::size_t nonzero = 0;
    double maximum = 0, wmin = 0, wmax = 0;
    for (std::size_t i = 0; i < result.displacement.size(); ++i) {
        const auto u = result.displacement[i];
        require(std::isfinite(u), "finite zero-rise displacement");
        nonzero += u != 0 ? 1 : 0;
        maximum = std::max(maximum, std::abs(u));
        if (i % 3 == 2) {
            wmin = std::min(wmin, u);
            wmax = std::max(wmax, u);
        }
    }
    std::cout << std::setprecision(17) << "zero-rise kind=" << static_cast<int>(kind)
              << " mixed=" << mixed << " tensor=" << tensor << " board4=" << board
              << " nonzero=" << nonzero << " max_abs_U=" << maximum << " nodal_w_pv=" << wmax - wmin
              << " rhs_norm=" << result.rhs_norm << " quadrature_T_min=" << *tmin
              << " quadrature_T_max=" << *tmax << " wall_seconds=" << seconds.count() << '\n';
    require(result.free_dofs > 0, "zero rise exercises free mechanical DOFs");
    require(result.zero_rhs, "T == T_ref must select the exact zero-RHS branch");
    require(result.rhs_norm == 0, "zero-rise RHS norm must be exactly zero");
    require(result.residual_norm == 0, "zero-rise residual norm must be exactly zero");
    require(result.iterations == 0, "zero rise must require no Krylov iterations");
    require(result.pc_used == "none", "zero rise must require no preconditioner");
    for (const auto u : result.displacement)
        require(u == 0, "every zero-rise displacement component must be exactly zero");
    require(wmax - wmin == 0, "zero-rise nodal peak-to-valley warpage must be exactly zero");
}

void zero_temperature_rise_recovery(bool tensor) {
    const auto test = thermal_delta_case(pf::Kind::Prism2, false, tensor);
    const auto result = take(pf::solve(test.grid, test.thermal, test.problem), "Prism2 zero rise");
    absolute_temperature_bits(test, result);
    const auto recovered = take(pf::internal::k2_projected_gradients(test.problem, result),
                                "Prism2 zero-rise recovery");
    require(recovered.size() == test.problem.cells.size(), "recover every Prism2 cell");
    double maximum = 0;
    for (const auto& g : recovered) {
        for (const auto mean : g.mean)
            maximum = std::max(maximum, std::abs(mean));
        for (const auto& component : g.grad)
            for (const auto& derivative : component)
                for (const auto coefficient : derivative)
                    maximum = std::max(maximum, std::abs(coefficient));
    }
    std::cout << std::setprecision(17) << "zero-rise recovery tensor=" << tensor
              << " max_abs_coefficient=" << maximum << '\n';
    for (const auto& g : recovered) {
        for (const auto mean : g.mean)
            require(mean == 0, "Prism2 zero-rise recovered mean must be exactly zero");
        for (const auto& component : g.grad)
            for (const auto& derivative : component)
                for (const auto coefficient : derivative)
                    require(coefficient == 0,
                            "Prism2 zero-rise projected gradient must be exactly zero");
    }
}

void signed_temperature_rise(pf::Kind kind, bool mixed, bool tensor, double rise) {
    auto test = thermal_delta_case(kind, mixed, tensor);
    std::fill(test.thermal.T_cell.begin(), test.thermal.T_cell.end(), kAbsoluteReference + rise);
    std::fill(test.thermal.T_face.begin(), test.thermal.T_face.end(), kAbsoluteReference + rise);
    const auto result = take(pf::solve(test.grid, test.thermal, test.problem), "signed-rise solve");
    absolute_temperature_bits(test, result);
    require(result.free_dofs > 0 && !result.zero_rhs && result.rhs_norm > 0,
            "heating/cooling exercises nonzero free-DOF thermal load");
    require(result.reason > 0, "heating/cooling has positive convergence reason");
    require(result.residual_norm <= kResidualDoor * result.rhs_norm,
            "heating/cooling satisfies unchanged multiplicative residual gate");
    double error = 0;
    for (std::size_t n = 0; n < result.nodes.size(); ++n)
        for (std::size_t d = 0; d < 3; ++d) {
            const auto u = result.displacement[3 * n + d];
            require(std::isfinite(u), "finite heating/cooling displacement");
            error = std::max(error, std::abs(u - kAlpha * rise * result.nodes[n][d]));
        }
    require(error <= kPatchDoor, "heating/cooling reproduces signed stress-free dilation");
}

void nonfinite_temperature(bool face, double value) {
    auto test = thermal_delta_case(pf::Kind::Hex27, false, false);
    (face ? test.thermal.T_face : test.thermal.T_cell).front() = value;
    const auto result = pf::solve(test.grid, test.thermal, test.problem);
    require(!result && result.error().path == "fvm/temperature_map",
            "nonfinite source temperature must fail through fvm/temperature_map");
}

// Optional same-machine parent capture/check. Normal runs still exercise the
// nonuniform solve and independent absolute-temperature contract. Capture with
// CHIPCAE_THERMAL_DELTA_CAPTURE=1 and CHIPCAE_THERMAL_DELTA_BASELINE_DIR set;
// remove CAPTURE to compare a later revision against those immutable files.
void nonuniform_parent_comparison(const pf::Result& result, const std::string& name) {
    const auto* directory = std::getenv("CHIPCAE_THERMAL_DELTA_BASELINE_DIR");
    if (!directory || !*directory)
        return;
    const auto path = std::filesystem::path(directory) / (name + ".txt");
    std::vector<std::uint64_t> signature;
    const auto scalar = [&](double x) { signature.push_back(std::bit_cast<std::uint64_t>(x)); };
    signature.push_back(result.nodes.size());
    for (const auto& x : result.nodes)
        for (const auto a : x)
            scalar(a);
    signature.push_back(result.cell_nodes.size());
    for (const auto& ids : result.cell_nodes) {
        signature.push_back(ids.size());
        signature.insert(signature.end(), ids.begin(), ids.end());
    }
    signature.push_back(result.temperature_points.size());
    for (const auto& q : result.temperature_points) {
        signature.push_back(q.cv);
        for (const auto a : q.position)
            scalar(a);
        scalar(q.capacity_weight);
    }
    signature.push_back(result.temperature.size());
    for (const auto t : result.temperature)
        scalar(t);
    if (const auto* capture = std::getenv("CHIPCAE_THERMAL_DELTA_CAPTURE")) {
        require(std::string(capture) == "1", "parent capture flag must be 1 or unset");
        require(!std::filesystem::exists(path), "never overwrite the parent snapshot");
        std::ofstream out(path);
        out << signature.size() << ' ' << result.displacement.size() << '\n';
        for (const auto word : signature)
            out << word << '\n';
        for (const auto u : result.displacement)
            out << std::bit_cast<std::uint64_t>(u) << '\n';
        out.close();
        require(out.good(), "write complete parent snapshot");
        return;
    }
    std::ifstream in(path);
    std::size_t signatures{}, displacements{};
    require(bool(in >> signatures >> displacements), "read parent snapshot header");
    require(signatures == signature.size() && displacements == result.displacement.size(),
            "parent/candidate field sizes agree");
    for (const auto expected : signature) {
        std::uint64_t word{};
        require(bool(in >> word) && word == expected,
                "parent topology, ordering and absolute-temperature IEEE bits agree");
    }
    double difference = 0, scale = 0;
    for (const auto u : result.displacement) {
        std::uint64_t word{};
        require(bool(in >> word), "read parent displacement");
        const auto parent = std::bit_cast<double>(word);
        require(std::isfinite(parent) && std::isfinite(u), "finite comparison displacements");
        difference = std::max(difference, std::abs(u - parent));
        scale = std::max(scale, std::abs(parent));
    }
    in >> std::ws;
    require(in.eof() && !in.bad(), "read complete parent snapshot without trailing data");
    require(scale > 0, "nonuniform parent displacement denominator must be nonzero");
    std::cout << std::setprecision(17) << "nonuniform parent comparison " << name
              << " max_abs_difference=" << difference
              << " relative_difference=" << difference / scale << '\n';
    require(difference / scale <= 1e-8, "nonuniform displacement agrees with parent within 1e-8");
}

void nonuniform_temperature_rise(pf::Kind kind, bool mixed, bool tensor, const std::string& name) {
    auto test = thermal_delta_case(kind, mixed, tensor);
    const auto field = [](pf::Point x) {
        return kAbsoluteReference + 3 + 2 * x[0] - x[1] + .5 * x[2];
    };
    for (std::size_t c = 0; c < test.grid.cv_volume.size(); ++c)
        test.thermal.T_cell[c] = field(test.grid.cv_centroid[c]);
    for (std::size_t f = 0; f < test.grid.faces.size(); ++f)
        test.thermal.T_face[f] = field(test.grid.faces[f].centroid);
    const auto result = take(pf::solve(test.grid, test.thermal, test.problem), "affine-rise solve");
    absolute_temperature_bits(test, result);
    require(result.free_dofs > 0 && !result.zero_rhs && result.rhs_norm > 0 && result.reason > 0,
            "nonuniform rise solves a nonzero load on free DOFs");
    require(result.residual_norm <= kResidualDoor * result.rhs_norm,
            "nonuniform rise satisfies unchanged multiplicative residual gate");
    nonuniform_parent_comparison(result, name);
}

void recovery_requires_temperature_delta() {
    const auto test = thermal_delta_case(pf::Kind::Prism2, false, false);
    const auto solved = take(pf::solve(test.grid, test.thermal, test.problem), "Prism2 solve");
    // A result with only absolute temperatures cannot reconstruct the thermal load.
    pf::Result incomplete;
    incomplete.nodes = solved.nodes;
    incomplete.displacement = solved.displacement;
    incomplete.cell_nodes = solved.cell_nodes;
    incomplete.temperature = solved.temperature;
    incomplete.temperature_points = solved.temperature_points;
    const auto recovered = pf::internal::k2_projected_gradients(test.problem, incomplete);
    require(!recovered && recovered.error().path == "vem/k2/accessor",
            "Prism2 recovery must reject a result without independently mapped temperature rise");
}
} // namespace
int main(int argc, char** argv) {
    PetscSession petsc(argc, argv);
    Suite suite;
    suite.run("Hex27 + VEM k1 thermal product patch", [] { patch(pf::Kind::Prism1); });
    suite.run("Hex27 + VEM k2 thermal product patch", [] { patch(pf::Kind::Prism2); });
    suite.run("Hex27 + VEM k1 explicit BoomerAMG", [] { patch(pf::Kind::Prism1, "boomeramg"); });
    suite.run("Hex27 + VEM k2 explicit BoomerAMG", [] { patch(pf::Kind::Prism2, "boomeramg"); });
    suite.run("explicit colagg product contract", colagg_product);
    suite.run("disconnected zero-RHS body guard", floating_body);
    for (const auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2})
        for (const auto mixed : {false, true}) {
            if (mixed && kind == pf::Kind::Hex27)
                continue;
            for (const auto tensor : {false, true}) {
                const auto name = "kind=" + std::to_string(static_cast<int>(kind)) +
                                  " mixed=" + std::to_string(mixed) +
                                  " tensor=" + std::to_string(tensor);
                suite.run("exact zero temperature rise " + name,
                          [&] { zero_temperature_rise(kind, mixed, tensor); });
                for (const auto rise : {-kRise, kRise})
                    suite.run("signed temperature rise " + std::to_string(rise) + " " + name,
                              [&] { signed_temperature_rise(kind, mixed, tensor, rise); });
                suite.run("nonuniform temperature rise " + name,
                          [&] { nonuniform_temperature_rise(kind, mixed, tensor, name); });
            }
        }
    suite.run("4x4 layered board exact zero rise with pmg_colagg",
              [] { zero_temperature_rise(pf::Kind::Hex27, false, false, true); });
    for (const auto tensor : {false, true})
        suite.run("Prism2 exact zero-rise recovery tensor=" + std::to_string(tensor),
                  [&] { zero_temperature_rise_recovery(tensor); });
    for (const auto face : {false, true})
        for (const auto value :
             {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
            suite.run("nonfinite temperature face=" + std::to_string(face) +
                          (std::isnan(value) ? " NaN" : " Inf"),
                      [&] { nonfinite_temperature(face, value); });
    suite.run("Prism2 recovery requires independently mapped temperature rise",
              recovery_requires_temperature_delta);
    return suite.finish();
}
