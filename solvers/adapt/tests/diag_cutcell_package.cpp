#include "../src/cutcell_coupled_goal.hpp"
#include "../src/cutcell_fine_operator.hpp"
#include "chipcae/adapt/cutcell/loop.hpp"
#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "common.hpp"
#include "package_fixture.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <sstream>

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
namespace {
detail::HeatTransferAudit project_finest_heat(const Mesh& coarse,
                                              const Mesh& fine,
                                              const Solution& heat,
                                              MechanicsProblem& mechanics) {
    std::vector<std::size_t> coarse_owner(coarse.pieces.size()), fine_owner(fine.pieces.size());
    std::map<std::uint64_t, std::vector<std::size_t>> by_leaf;
    for (std::size_t e = 0; e < coarse.cells.size(); ++e)
        for (auto p : coarse.cells[e].pieces) {
            coarse_owner[p] = e;
            by_leaf[coarse.pieces[p].leaf].push_back(p);
        }
    for (std::size_t e = 0; e < fine.cells.size(); ++e)
        for (auto p : fine.cells[e].pieces)
            fine_owner[p] = e;
    const auto length = coarse.domain.upper - coarse.domain.lower;
    const double tolerance = 1e-11 * norm(length);
    std::vector<std::array<double, 4>> moments(coarse.cells.size());
    std::vector<double> volume_sum(coarse.cells.size());
    Mesh integration;
    integration.vertices = fine.vertices;
    integration.pieces = fine.pieces;
    integration.cells.resize(1);
    double fine_integral = 0, consistent_integral = 0;
    std::vector<std::size_t> fine_to_coarse(fine.pieces.size());
    for (std::size_t p = 0; p < fine.pieces.size(); ++p) {
        const auto& piece = fine.pieces[p];
        const auto leaves = coarse.background.locate(piece.centroid, tolerance);
        test::require(bool(leaves), leaves.error.c_str());
        std::optional<std::size_t> owner;
        for (auto leaf : *leaves.value)
            for (auto cp : by_leaf.at(leaf)) {
                if (coarse.pieces[cp].material != piece.material)
                    continue;
                bool inside = true;
                for (const auto& polygon : coarse.pieces[cp].polygons) {
                    const auto a = coarse.vertices[polygon.front()];
                    Vec3 normal{};
                    for (std::size_t j = 1; j + 1 < polygon.size(); ++j)
                        normal = normal + cross(coarse.vertices[polygon[j]] - a,
                                                coarse.vertices[polygon[j + 1]] - a);
                    if (dot(normal, piece.centroid - a) > 1e-14 * norm(length) * norm(normal))
                        inside = false;
                }
                if (inside) {
                    test::require(!owner || *owner == coarse_owner[cp],
                                  "fine piece has multiple coarse owners");
                    owner = coarse_owner[cp];
                }
            }
        test::require(bool(owner), "fine retained piece has no coarse owner");
        const auto e = *owner, fe = fine_owner[p];
        fine_to_coarse[p] = e;
        volume_sum[e] += piece.volume;
        integration.cells[0].pieces = {p};
        const auto temperature = [&](const Vec3& x) {
            return heat.field.value(fe, heat.projection[fe], x) - 293.15;
        };
        fine_integral += piece.volume * temperature(piece.centroid);
        const double integral = k2::integrate_cell(integration, 0, temperature);
        moments[e][0] += integral;
        consistent_integral += integral;
        for (std::size_t j = 0; j < 3; ++j)
            moments[e][j + 1] += k2::integrate_cell(integration, 0, [&](const Vec3& x) {
                return temperature(x) * (x[j] - coarse.cells[e].centroid[j]) / length[j];
            });
    }
    mechanics.delta_temperature.resize(coarse.cells.size());
    mechanics.temperature_gradient.resize(coarse.cells.size());
    double projected_integral = 0, volume_defect = 0;
    for (std::size_t e = 0; e < coarse.cells.size(); ++e) {
        const auto& c = coarse.cells[e];
        volume_defect = std::max(volume_defect, std::abs(volume_sum[e] / c.volume - 1));
        test::require(std::abs(volume_sum[e] / c.volume - 1) < 1e-10,
                      "nested retained-piece volume mismatch");
        mechanics.delta_temperature[e] = moments[e][0] / c.volume;
        projected_integral += moments[e][0];
        std::array<Vec3, 3> matrix{};
        Vec3 rhs{moments[e][1], moments[e][2], moments[e][3]};
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = 0; j < 3; ++j)
                matrix[i][j] = k2::integrate_cell(coarse, e, [&](const Vec3& x) {
                    return (x[i] - c.centroid[i]) * (x[j] - c.centroid[j]) /
                           (length[i] * length[j]);
                });
        for (std::size_t k = 0; k < 3; ++k) {
            std::size_t pivot = k;
            for (std::size_t i = k + 1; i < 3; ++i)
                if (std::abs(matrix[i][k]) > std::abs(matrix[pivot][k]))
                    pivot = i;
            test::require(std::abs(matrix[pivot][k]) > 1e-28, "singular temperature L2 projection");
            std::swap(matrix[k], matrix[pivot]);
            std::swap(rhs[k], rhs[pivot]);
            for (std::size_t i = k + 1; i < 3; ++i) {
                const double ratio = matrix[i][k] / matrix[k][k];
                for (std::size_t j = k; j < 3; ++j)
                    matrix[i][j] -= ratio * matrix[k][j];
                rhs[i] -= ratio * rhs[k];
            }
        }
        Vec3 gradient{};
        for (std::size_t i = 3; i-- > 0;) {
            double value = rhs[i];
            for (std::size_t j = i + 1; j < 3; ++j)
                value -= matrix[i][j] * gradient[j];
            gradient[i] = value / matrix[i][i];
        }
        for (std::size_t j = 0; j < 3; ++j)
            mechanics.temperature_gradient[e][j] = gradient[j] / length[j];
    }
    const double conservation = std::abs(fine_integral) > 0
                                    ? std::abs(projected_integral / fine_integral - 1)
                                    : std::abs(projected_integral - fine_integral);
    test::require(conservation < 1e-10, "finest heat projection integral conservation");
    std::cout << "finest_heat_L2_projection fine_cells=" << fine.cells.size()
              << " coarse_cells=" << coarse.cells.size()
              << " relative_integral_defect=" << conservation
              << " relative_volume_defect=" << volume_defect << std::endl;
    double error = 0, denominator = 0;
    for (std::size_t p = 0; p < fine.pieces.size(); ++p) {
        integration.cells[0].pieces = {p};
        const auto fe = fine_owner[p], ce = fine_to_coarse[p];
        const auto source = [&](const Vec3& x) {
            return heat.field.value(fe, heat.projection[fe], x) - 293.15;
        };
        error += k2::integrate_cell(integration, 0, [&](const Vec3& x) {
            return std::pow(temperature_value(coarse, mechanics, ce, x) - source(x), 2);
        });
        denominator += k2::integrate_cell(
            integration, 0, [&](const Vec3& x) { return std::pow(source(x), 2); });
    }
    detail::HeatTransferAudit audit;
    audit.centroid_integral = fine_integral;
    audit.consistent_integral = consistent_integral;
    audit.projected_integral = projected_integral;
    audit.relative_volume_defect = volume_defect;
    audit.absolute_L2 = std::sqrt(error);
    audit.relative_L2_defined = denominator > 0;
    audit.relative_L2 = denominator > 0 ? std::sqrt(error / denominator) : 0;
    std::cout << "retained_heat_transfer consistent_integral=" << consistent_integral
              << " centroid_integral=" << fine_integral << " integral_rule_absolute_difference="
              << std::abs(fine_integral - consistent_integral)
              << " L2_absolute=" << audit.absolute_L2 << " L2_relative=" << audit.relative_L2
              << " relative_defined=" << audit.relative_L2_defined << std::endl;
    const double consistent_defect =
        std::abs(consistent_integral) > 0
            ? std::abs(projected_integral - consistent_integral) / std::abs(consistent_integral)
            : std::abs(projected_integral - consistent_integral);
    std::cout << "retained_heat_transfer consistent_integral_defect=" << consistent_defect
              << " integral_relative_defined=" << (std::abs(consistent_integral) > 0) << std::endl;
    return audit;
}

#if !defined(CHIPCAE_CUTCELL_PACKAGE_TRANSFER_ONLY)
Mesh replay_mesh(package_study::Fixture& f, const char* path, unsigned level) {
    std::ifstream history(path);
    test::require(bool(history), "cannot open marking history");
    unsigned applied = 0;
    std::string line;
    while (applied < level && std::getline(history, line)) {
        const std::string prefix = "adaptive_marks L=" + std::to_string(applied) + " ids=";
        const auto at = line.find(prefix);
        if (at == std::string::npos)
            continue;
        std::istringstream input(line.substr(at + prefix.size()));
        std::vector<Request> marks;
        std::uint64_t id{};
        while (input >> id)
            marks.push_back({id, Split::Octree});
        test::require(!marks.empty(), "empty replay level");
        const auto refined = f.background.refine(marks);
        test::require(bool(refined), refined.error.c_str());
        ++applied;
    }
    test::require(applied == level, "incomplete replay history");
    auto mesh = build_mesh(f.background, f.geometry);
    test::require(bool(mesh), mesh.error.c_str());
    return std::move(*mesh.value);
}
void frozen_replay(const char* path, unsigned level, unsigned finest) {
    package_study::Fixture f, fine;
    const auto fine_mesh = replay_mesh(fine, path, finest);
    const auto fine_heat = solve_heat(fine_mesh, fine.heat);
    test::require(bool(fine_heat), fine_heat.error.c_str());
    const auto mesh = replay_mesh(f, path, level);
    const auto heat = solve_heat(mesh, f.heat);
    test::require(bool(heat), heat.error.c_str());
    test::require(bool(set_temperature(mesh, *heat.value, 293.15, f.mechanics)), "own heat");
    const auto own = k2::mechanics_state(mesh, f.mechanics);
    test::require(bool(own), own.error.c_str());
    const auto q = quantities(mesh,
                              f.heat,
                              f.mechanics,
                              *heat.value,
                              *own.value,
                              293.15,
                              &*f.options.traction_restriction);
    test::require(bool(q), q.error.c_str());
    k2::Problem p;
    p.materials = f.mechanics.materials;
    p.delta_temperature = f.mechanics.delta_temperature;
    p.temperature_gradient = f.mechanics.temperature_gradient;
    p.dirichlet = [&](const Vec3& x, std::size_t d) { return f.mechanics.dirichlet(0, x, d); };
    const auto dual = k2::solve_adjoint(*own.value->field.quadratic, q.value->derivative[1]);
    test::require(bool(dual), dual.error.c_str());
    const auto load = chipcae::adapt::cutcell::detail::thermal_goal_load(
        mesh, p, *heat.value, *dual.value, *q.value, 1);
    test::require(bool(load), load.error.c_str());
    const auto thermal = heat_goal_estimate(mesh, f.heat, *heat.value, *load.value);
    test::require(bool(thermal), thermal.error.c_str());
    project_finest_heat(mesh, fine_mesh, *fine_heat.value, f.mechanics);
    const auto frozen = k2::mechanics_state(mesh, f.mechanics);
    test::require(bool(frozen), frozen.error.c_str());
    const auto fq = quantities(mesh,
                               f.heat,
                               f.mechanics,
                               *heat.value,
                               *frozen.value,
                               293.15,
                               &*f.options.traction_restriction);
    test::require(bool(fq), fq.error.c_str());
    const double difference = std::abs(q.value->value[1] - fq.value->value[1]);
    const double eta = thermal.value->eta;
    std::cout << std::setprecision(10) << "frozen_replay L=" << level << " finest=" << finest
              << " own_Qwarp=" << q.value->value[1] << " frozen_Qwarp=" << fq.value->value[1]
              << " abs_difference=" << difference << " eta_thermal=" << eta
              << " difference_over_eta=" << (eta > 0 ? difference / eta : 0.) << std::endl;
}
#endif
} // namespace
namespace chipcae::adapt::cutcell::detail {
HeatTransferAudit retained_heat_transfer_audit(const Mesh& coarse,
                                               const Mesh& fine,
                                               const cutcell::Solution& heat,
                                               MechanicsProblem& mechanics) {
    return project_finest_heat(coarse, fine, heat, mechanics);
}
} // namespace chipcae::adapt::cutcell::detail
#if !defined(CHIPCAE_CUTCELL_PACKAGE_TRANSFER_ONLY)
int main() {
    try {
        if (const auto replay = std::getenv("CHIPCAE_CUTCELL_REPLAY_MARKS")) {
            const auto level = std::getenv("CHIPCAE_CUTCELL_REPLAY_LEVEL");
            const auto finest = std::getenv("CHIPCAE_CUTCELL_FROZEN_LEVEL");
            test::require(level && finest, "frozen replay requires target and finest levels");
            frozen_replay(replay,
                          static_cast<unsigned>(std::stoul(level)),
                          static_cast<unsigned>(std::stoul(finest)));
            return 0;
        }
        const bool report_only = std::getenv("CHIPCAE_CUTCELL_DIAGNOSTIC_REPORT") != nullptr;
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
            << std::setprecision(10)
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
#if defined(__linux__)
            std::ifstream mem("/proc/meminfo");
            std::string line;
            while (std::getline(mem, line)) {
                std::istringstream input(line);
                std::string key;
                std::uint64_t kb = 0;
                if (input >> key >> kb && key == "MemAvailable:" && kb < 4 * 1024 * 1024)
                    throw std::runtime_error("diagnostic MemAvailable below 4 GiB");
            }
#endif
            test::require(l.heat_balance < 1e-12 && l.force_balance < 1e-10,
                          "product equilibrium residual");
        };
        const auto report = run_loop(*background.value, g, heat, mechanics, options, progress);
        if (report_only) {
            std::cout << "measured_gate_d="
                      << (report && report.value->stop.converged ? "GREEN" : "RED")
                      << " reason=" << (report ? report.value->stop.reason : report.error)
                      << std::endl;
            return 0;
        }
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
#endif
