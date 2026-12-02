#include "chipcae/adapt/cutcell/loop.hpp"
#include "common.hpp"

#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <sstream>

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        // SI throughout: length m, heat W/m^3, elasticity Pa, expansion 1/K.
        Geometry g;
        g.domain = {{-.005, -.005, 0}, {.005, .005, .0012}};
        const double angle = 17 * std::numbers::pi / 180;
        const Vec3 u{std::cos(angle), std::sin(angle), 0}, v{-std::sin(angle), std::cos(angle), 0};
        g.regions = {{2,
                      {{u, .003},
                       {-u, .003},
                       {v, .003},
                       {-v, .003},
                       {{0, 0, -1}, -.0006},
                       {{0, 0, 1}, .001}}},
                     {1, {{{0, 0, 1}, .0006}}},
                     {3, {}}};
        const std::array<std::vector<double>, 3> seed{
            {{-.005, -.0025, 0, .0025, .005}, {-.005, -.0025, 0, .0025, .005}, {0, .0006, .0012}}};
        auto background = Background::create(g.domain, seed, 1000000, {.0006});
        test::require(bool(background), background.error.c_str());
        const Materials materials{
            {1, {5, 20e9, .3, 17e-6}}, {2, {150, 130e9, .28, 2.6e-6}}, {3, {.8, 20e9, .3, 10e-6}}};
        HeatProblem heat;
        heat.materials = materials;
        constexpr double reference = 293.15;
        heat.dirichlet =
            [reference](std::size_t, const Vec3& x, std::size_t) -> std::optional<double> {
            if (std::abs(x[2]) < 1e-14)
                return reference;
            return std::nullopt;
        };
        heat.source = [](const Vec3&, int material) { return material == 2 ? 1e8 : 0.; };
        MechanicsProblem mechanics;
        mechanics.materials = materials;
        // Constraints depend only on the domain corners, which survive every rebuild.
        auto initial = build_mesh(*background.value, g);
        test::require(bool(initial), initial.error.c_str());
        mechanics.dirichlet = rigid_constraints(*initial.value);
        LoopOptions options;
        options.maximum_levels = 40;
        options.traction_restriction = TractionRestriction{{}, u, v, .003, .003, .0006, .001, 2};
        options.reference_temperature = reference;
        options.characteristic = {1.44, .8, .01, 0., 14.4e-6, 20e9, .0001456};
        options.tolerances = {.01, .02, .05};
        for (auto& p : options.gci_policy)
            p = {2., .5, 1e-10, 16.};
        auto missing = options;
        missing.tolerances[1] = std::nullopt;
        test::require(!run_loop(*background.value, g, heat, mechanics, missing),
                      "missing threshold must fail");
        std::cout
            << std::setprecision(9)
            << "level leaves cells merged heat_CVs mech_free_DOFs Q_T Q_warp Q_trac eta_T eta_warp "
               "eta_trac rho_T rho_warp rho_trac GCI_T GCI_warp GCI_trac Stern_T Stern_warp "
               "Stern_trac peak_RSS_MiB seconds heat_balance force_balance moment |F| |M|\n";
        const auto start = std::chrono::steady_clock::now();
        const auto progress = [start](const LoopLevel& l) {
            std::cout << l.level << ' ' << l.leaves << ' ' << l.cells << ' ' << l.merged << ' '
                      << l.heat_cvs << ' ' << l.mechanics_free_dofs;
            for (double q : l.qoi)
                std::cout << ' ' << q;
            for (double e : l.eta)
                std::cout << ' ' << e;
            for (double r : l.rho)
                std::cout << ' ' << r;
            for (const auto& cross : l.gci) {
                std::cout << ' ';
                if (cross)
                    std::cout << cross->value;
                else
                    std::cout << "pending";
            }
            for (const auto& cross : l.gci)
                std::cout << ' ' << (cross && cross->oscillatory ? 1 : 0);
            std::cout << ' ' << l.peak_rss_mib << ' ' << l.wall_seconds << ' ' << l.heat_balance
                      << ' ' << l.force_balance << ' ' << l.moment_defect << ' '
                      << norm(l.interface_force) << ' ' << norm(l.interface_moment)
                      << " reason=" << l.stop_reason << std::endl;
            const double elapsed =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            std::cout << "diagnostic elapsed_seconds=" << elapsed;
            for (double f : l.interface_force)
                std::cout << " F=" << f;
            for (double m : l.interface_moment)
                std::cout << " M=" << m;
            std::cout << std::endl;
            if (l.peak_rss_mib >= 12000 || elapsed >= 2400)
                throw std::runtime_error("diagnostic memory/time ceiling");
            std::ifstream mem("/proc/meminfo");
            std::string line;
            while (std::getline(mem, line)) {
                std::istringstream input(line);
                std::string key;
                std::uint64_t kb = 0;
                if (input >> key >> kb && key == "MemAvailable:" && kb < 4 * 1024 * 1024)
                    throw std::runtime_error("diagnostic MemAvailable below 4 GiB");
            }
            test::require(l.heat_balance < 1e-12 && l.force_balance < 1e-10,
                          "product equilibrium residual");
        };
        const auto report = run_loop(*background.value, g, heat, mechanics, options, progress);
        test::require(bool(report), report.error.c_str());
        test::require(report.value->stop.converged,
                      "real geometry must converge without reference evidence");
        test::require(report.value->levels.size() >= 2, "GCI requires actual refinement history");
        test::require(report.value->levels.back().leaves > report.value->levels.front().leaves,
                      "no background refinement");
        test::require(report.value->levels.front().merged > 0, "package does not exercise merging");
        bool die_top_cut = false;
        for (const auto& f : report.value->mesh.faces)
            if (f.owners.size() == 2) {
                bool on_top = true;
                for (auto id : f.vertices)
                    on_top = on_top && std::abs(report.value->mesh.vertices[id][2] - .001) < 1e-14;
                const auto a = report.value->mesh.cells[f.owners[0]].material,
                           b = report.value->mesh.cells[f.owners[1]].material;
                die_top_cut = die_top_cut || (on_top && a != b && (a == 2 || b == 2));
            }
        test::require(die_top_cut, "embedded die top has no real z-cut interface");
        for (const auto& door : report.value->stop.doors)
            test::require(door.passed, "stop door did not pass");
        std::cout << "converged: " << report.value->stop.reason << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
