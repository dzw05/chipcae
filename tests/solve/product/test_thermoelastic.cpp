#include "chipcae/adapt/stop.hpp"
#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "chipcae/solvers/fvm/thermal.hpp"
#include "fvm_test_util.hpp"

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
    require(!pf::solve(grid, thermal, p), "unavailable colagg must fail closed");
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
    suite.run("disconnected zero-RHS body guard", floating_body);
    return suite.finish();
}
