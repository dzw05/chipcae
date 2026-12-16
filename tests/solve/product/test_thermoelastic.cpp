#include "chipcae/adapt/stop.hpp"
#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "chipcae/solvers/fvm/thermal.hpp"
#include "fvm_test_util.hpp"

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
    return suite.finish();
}
