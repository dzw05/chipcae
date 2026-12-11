#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "chipcae/solvers/fvm/thermal.hpp"
#include "fvm_test_util.hpp"

#include <chrono>
#include <numbers>

using namespace fvm_test;
namespace pf = chipcae::solvers::fem::product;
namespace {
constexpr double kPatchDoor = 2e-8, kResidualDoor = 1e-7;
constexpr double kPi = std::numbers::pi;

bool boundary(const pf::Point& x) {
    return x[0] == 0 || x[0] == 1 || x[1] == 0 || x[1] == 1 || x[2] == 0 || x[2] == 1;
}
bool selected_master(const pf::Point& x) {
    return x[0] == .5 && x[1] == 0 && x[2] == 0;
}
double affine(const pf::Point& x, std::size_t d) {
    constexpr std::array<double, 3> a{.01, -.02, .03};
    constexpr std::array<std::array<double, 3>, 3> B{
        {{.02, .01, -.01}, {0, .03, .02}, {.01, -.02, .04}}};
    double value = a[d];
    for (std::size_t j = 0; j < 3; ++j)
        value += B[d][j] * x[j];
    return value;
}
double smooth(const pf::Point& x) {
    return .1 * std::sin(kPi * x[0]) * std::cos(kPi * x[1]) * std::cos(kPi * x[2]);
}

// Local copy of the product patch construction: synthetic thermal input,
// Hex27 on the left, and matching k=1 prisms on the right.
struct Patch {
    fv::FvGrid grid;
    fv::ThermalResult thermal;
    pf::Problem problem;

    explicit Patch(int n) {
        const auto arrays = cube(n);
        grid = take(fv::build_grid(arrays), "FV grid");
        fv::ThermalProblem heat;
        heat.k.assign(grid.cv_volume.size(), {1, 1, 1});
        heat.q_vol.assign(grid.cv_volume.size(), 0);
        heat.T_ref = 0;
        heat.rtol = 2e-11;
        for (std::size_t f = 0; f < grid.faces.size(); ++f)
            if (grid.faces[f].hi < 0) {
                fv::ThermalBc bc{};
                bc.kind = fv::ThermalBc::Kind::Dirichlet;
                bc.target = "layer:solid";
                bc.T = 3;
                bc.face = f;
                heat.bcs.push_back(bc);
            }
        thermal = take(fv::solve_thermal(grid, arrays, heat, chipcae::Communicator::world()),
                       "heat solve");
        problem.preconditioner = "gamg";
        problem.reference_temperature = 0;
        problem.heat_capacity.assign(grid.cv_volume.size(), 1);
        for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
            const auto e = static_cast<std::size_t>(grid.cv_elem[cv]);
            const auto lo = vertex(arrays, e, 0), hi = vertex(arrays, e, 6);
            pf::Cell c;
            c.kind = lo[0] < .5 ? pf::Kind::Hex27 : pf::Kind::Prism1;
            c.source_cv = cv;
            c.material = {2, .2, 0};
            c.footprint = {{lo[0], lo[1]}, {hi[0], lo[1]}, {hi[0], hi[1]}, {lo[0], hi[1]}};
            c.z0 = lo[2];
            c.z1 = hi[2];
            c.eta = 1;
            problem.cells.push_back(c);
        }
    }
};

void converged(const pf::Result& result) {
    require(result.zero_rhs || result.reason > 0, "positive KSP reason");
    require(result.residual_norm <= kResidualDoor * result.rhs_norm,
            "R5 multiplicative true residual");
}

void linear_data() {
    bool all_levels_checked = true;
    for (const int n : {2, 4}) {
        Patch patch(n);
        patch.problem.essential = [](const pf::Point& x, std::size_t d) -> std::optional<double> {
            if (boundary(x))
                return affine(x, d);
            return std::nullopt;
        };
        const auto result = take(pf::solve(patch.grid, patch.thermal, patch.problem),
                                 "linear slave essential N=" + std::to_string(n));
        converged(result);
        require(result.displacement.size() == 3 * result.nodes.size(), "full vector recovery");
        double error = 0, max_abs_prescribed = 0;
        for (std::size_t i = 0; i < result.nodes.size(); ++i)
            for (std::size_t d = 0; d < 3; ++d) {
                error = std::max(
                    error, std::abs(result.displacement[3 * i + d] - affine(result.nodes[i], d)));
                if (boundary(result.nodes[i]))
                    max_abs_prescribed =
                        std::max(max_abs_prescribed, std::abs(affine(result.nodes[i], d)));
            }
        require(error <= kPatchDoor, "affine displacement reproduced at every node/component");
        std::cout << "linear N=" << n << " error=" << error << '\n';
        all_levels_checked &= result.slave_essential_checked > 0;
        require(result.max_slave_essential_deviation <= 1e-12 * std::max(1.0, max_abs_prescribed),
                "affine trace deviation is within the relative 1e-12 bound");
    }

    Patch support(4);
    support.problem.essential = [](const pf::Point& x, std::size_t) -> std::optional<double> {
        if (x[0] == 0)
            return 0;
        return std::nullopt;
    };
    const auto result = take(pf::solve(support.grid, support.thermal, support.problem),
                             "zero support confined to x=0");
    converged(result);
    require(result.slave_essential_checked == 0, "x=0 support has no prescribed slaves");
    require(result.max_slave_essential_deviation == 0, "empty slave deviation is exactly zero");
    for (const auto value : result.displacement)
        require(value == 0, "zero support gives exact zero displacement");
    require(all_levels_checked, "linear data must count essential slaves at N=2 and N=4");
}

void smooth_data() {
    // Run all fixed levels even on the failing baseline, retaining the real
    // solve error for each level rather than stopping after N=2.
    std::string failures;
    for (const int n : {2, 4, 8}) {
        try {
            Patch patch(n);
            patch.problem.essential = [](const pf::Point& x, std::size_t) -> std::optional<double> {
                if (boundary(x))
                    return smooth(x);
                return std::nullopt;
            };
            const auto result = take(pf::solve(patch.grid, patch.thermal, patch.problem),
                                     "smooth slave essential N=" + std::to_string(n));
            converged(result);
            require(result.slave_essential_checked > 0,
                    "smooth data must count fully mastered essential slaves");
            const double h = 1.0 / n;
            const double cosine = std::cos(kPi * h / 2);
            const double lower = .1 * cosine * (1 - cosine);
            const double upper = .05 * kPi * kPi * h * h;
            require(lower <= result.max_slave_essential_deviation,
                    "smooth trace deviation satisfies the analytic O(h^2) lower bound");
            require(result.max_slave_essential_deviation <= upper,
                    "smooth trace deviation satisfies the analytic O(h^2) upper bound");
            std::cout << "smooth N=" << n << " deviation=" << result.max_slave_essential_deviation
                      << " lower=" << lower << " upper=" << upper << '\n';
        } catch (const std::exception& e) {
            failures += std::string(e.what()) + '\n';
        }
    }

    // Only x is free at this master. A node-wise decision would incorrectly
    // reject the independently fully prescribed smooth y and z components.
    try {
        Patch patch(4);
        patch.problem.essential = [](const pf::Point& x, std::size_t d) -> std::optional<double> {
            if (!boundary(x) || (selected_master(x) && d == 0))
                return std::nullopt;
            return d == 0 ? 0 : smooth(x);
        };
        const auto result = take(pf::solve(patch.grid, patch.thermal, patch.problem),
                                 "component-specific free master");
        converged(result);
        require(result.slave_essential_checked > 0,
                "component-specific data must count fully mastered y/z slaves");
        require(result.max_slave_essential_deviation > 0,
                "component-specific smooth y/z mismatch is recorded");
    } catch (const std::exception& e) {
        failures += std::string(e.what()) + '\n';
    }
    require(failures.empty(), failures);
}

void partial_free_masters() {
    Patch patch(4);
    patch.problem.essential = [](const pf::Point& x, std::size_t) -> std::optional<double> {
        if (!boundary(x) || selected_master(x))
            return std::nullopt;
        return smooth(x);
    };
    const auto conflict = pf::solve(patch.grid, patch.thermal, patch.problem);
    require(!conflict, "a free master with conflicting essential slave data must fail");
    require(conflict.error().path == "vem/constraints", "partial master conflict path");
    require(conflict.error().reason == "essential displacement conflicts with interface trace",
            "partial master conflict reason");

    // The fallback compares mismatch; it must still accept a zero mismatch
    // when this same master is free, rather than rejecting unconditionally.
    patch.problem.essential = [](const pf::Point& x, std::size_t) -> std::optional<double> {
        if (!boundary(x) || selected_master(x))
            return std::nullopt;
        return 0;
    };
    const auto zero = take(pf::solve(patch.grid, patch.thermal, patch.problem),
                           "zero boundary data with free interface master");
    converged(zero);
    require(zero.max_slave_essential_deviation == 0, "zero-data slave deviation is exactly zero");
    for (const auto value : zero.displacement)
        require(value == 0, "free-master zero mismatch gives exact zero displacement");
}
} // namespace

int main(int argc, char** argv) {
    PetscSession petsc(argc, argv);
    Suite suite;
    const auto start = std::chrono::steady_clock::now();
    suite.run("slave essential linear data", linear_data);
    suite.run("slave essential smooth data O(h^2)", smooth_data);
    suite.run("slave essential partial free masters still rejected", partial_free_masters);
    const auto elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << "slave essential acceptance runtime=" << elapsed << "s (budget=60s)\n";
    if (elapsed > 60) {
        std::cerr << "FAIL slave essential acceptance exceeded 60-second budget\n";
        return 1;
    }
    return suite.finish();
}
