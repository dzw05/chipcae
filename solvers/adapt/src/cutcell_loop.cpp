#include "chipcae/adapt/cutcell/amg.hpp"
#include "chipcae/adapt/cutcell/loop.hpp"
#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "cutcell_coupled_goal.hpp"
#include "cutcell_fine_operator.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <string_view>

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell {
Result<std::vector<Request>>
goal_marking(const Mesh& mesh, const DwrReport& dwr, const std::array<double, kQoiCount>& demand) {
    double largest = 0;
    for (double value : demand) {
        if (!std::isfinite(value) || value < 0)
            return {std::nullopt, "invalid relative goal demand"};
        largest = std::max(largest, value);
    }
    if (!(largest > 0))
        return {std::nullopt, "all relative goal demands vanish"};
    std::map<std::uint64_t, double> leaf_indicator;
    for (const auto& leaf : mesh.background.leaves())
        leaf_indicator.emplace(leaf.id, 0);
    for (const auto& cell : mesh.cells) {
        if (cell.leaves.empty() || !std::is_sorted(cell.leaves.begin(), cell.leaves.end()) ||
            std::adjacent_find(cell.leaves.begin(), cell.leaves.end()) != cell.leaves.end())
            return {std::nullopt, "invalid agglomerate background leaf keys"};
        for (auto id : cell.leaves)
            if (!leaf_indicator.contains(id))
                return {std::nullopt, "agglomerate references a missing background leaf"};
    }
    for (std::size_t q = 0; q < kQoiCount; ++q) {
        const auto& local = dwr.goal[q].indicators;
        if (local.size() != mesh.cells.size())
            return {std::nullopt, "goal marking indicator dimension mismatch"};
        for (double value : local)
            if (!std::isfinite(value) || value < 0)
                return {std::nullopt, "invalid squared DWR marking indicator"};
        const double total = std::accumulate(local.begin(), local.end(), 0.);
        if (!std::isfinite(total))
            return {std::nullopt, "nonfinite DWR marking indicator sum"};
        if (!(total > 0))
            continue;
        // Common rescaling prevents overflow and does not change Doerfler's set.
        const double priority = demand[q] / largest;
        for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
            const auto& leaves = mesh.cells[e].leaves;
            const double value =
                (local[e] / total) * priority * priority / static_cast<double>(leaves.size());
            for (auto id : leaves)
                leaf_indicator.at(id) += value;
        }
    }
    std::vector<double> local;
    for (const auto& leaf : mesh.background.leaves())
        local.push_back(leaf_indicator.at(leaf.id));
    const auto marked = doerfler(local, .5);
    if (!marked)
        return {std::nullopt, "Doerfler marking: " + marked.error};
    std::vector<Request> requests;
    for (auto i : *marked.value)
        requests.push_back({mesh.background.leaves()[i].id, Split::Octree});
    return {std::move(requests), {}};
}

static Result<LoopReport> run_loop_impl(Background background,
                                        const Geometry& geometry,
                                        const HeatProblem& heat_problem,
                                        MechanicsProblem mechanics_problem,
                                        const LoopOptions& options,
                                        const std::function<void(const LoopLevel&)>& progress,
                                        const LoopObserver& observer,
                                        const detail::CoupledTransferAudit& audit) {
    if ((options.mechanics_order != 1 && options.mechanics_order != 2) ||
        !(options.maximum_wall_seconds > 0))
        return {std::nullopt, "invalid mechanics order or wall-time budget"};
    if (options.maximum_levels < 2 || !std::isfinite(options.reference_temperature))
        return {std::nullopt,
                "adapt loop requires at least two levels and a finite reference temperature"};
    StopInput stop;
    stop.characteristic = options.characteristic;
    stop.tol_rel = options.tolerances;
    stop.gci_policy = options.gci_policy;
    for (std::size_t q = 0; q < kQoiCount; ++q) {
        if (!options.tolerances[q] || !std::isfinite(*options.tolerances[q]) ||
            !(*options.tolerances[q] > 0) || *options.tolerances[q] > 1)
            return {std::nullopt, "missing/invalid QoI tolerance"};
        const std::array<double, 2> values{1, 2};
        const std::array<std::size_t, 2> counts{1, 8};
        const auto policy = gci(values, counts, 1, options.gci_policy[q]);
        if (!policy)
            return {std::nullopt, "missing/invalid GCI policy: " + policy.error};
    }
    LoopReport report;
    const auto loop_start = std::chrono::steady_clock::now();
    for (std::size_t level = 0; level < options.maximum_levels; ++level) {
        const auto start = std::chrono::steady_clock::now();
        auto rebuilt = build_mesh(background, geometry);
        if (!rebuilt)
            return {std::nullopt, "mesh rebuild: " + rebuilt.error};
        auto& mesh = *rebuilt.value;
        std::vector<double> heat_warm, mechanics_warm;
        if (!report.levels.empty()) {
            auto t = transfer(report.mesh, report.heat, mesh);
            if (!t)
                return {std::nullopt, "heat transfer: " + t.error};
            heat_warm = std::move(*t.value);
            auto u = transfer(report.mesh, report.mechanics, mesh);
            if (!u)
                return {std::nullopt, "mechanics transfer: " + u.error};
            mechanics_warm = std::move(*u.value);
            // Transfers are complete. Release the previous primal systems before
            // assembling this level and its independent enriched heat mesh.
            report.mesh = Mesh{};
            report.heat = Solution{};
            report.mechanics = Solution{};
        }
        const auto early_rss = process_peak_rss_mib();
        if (!early_rss)
            return {std::nullopt, early_rss.error};
        if (*early_rss.value > kMaximumPeakRssMiB)
            return {std::nullopt, "peak RSS exceeds 15360 MiB before solve"};
        std::optional<Mesh> heat_geometry;
        if (audit)
            heat_geometry = mesh;
        const auto heat_start = std::chrono::steady_clock::now();
        auto heat = solve_heat(mesh, heat_problem, heat_warm);
        const double heat_seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - heat_start).count();
        if (!heat)
            return {std::nullopt, "heat solve: " + heat.error};
        const auto temperature =
            set_temperature(mesh, *heat.value, options.reference_temperature, mechanics_problem);
        if (!temperature)
            return {std::nullopt, temperature.error};
        auto mechanics = options.mechanics_order == 2
                             ? k2::mechanics_state(mesh, mechanics_problem, mechanics_warm)
                             : solve_mechanics(mesh, mechanics_problem, mechanics_warm);
        if (!mechanics)
            return {std::nullopt, "mechanics solve: " + mechanics.error};
        if (audit)
            audit(*heat_geometry, mesh, *heat.value, mechanics_problem, *mechanics.value);
        heat_geometry.reset();
        const auto heat_eq = heat_balance(mesh, heat_problem, *heat.value);
        if (!heat_eq)
            return {std::nullopt, "heat indicators: " + heat_eq.error};
        const auto mech_eq = mechanics_balance(mesh, mechanics_problem, *mechanics.value);
        if (!mech_eq)
            return {std::nullopt, "mechanics indicators: " + mech_eq.error};
        const auto qoi =
            quantities(mesh,
                       heat_problem,
                       mechanics_problem,
                       *heat.value,
                       *mechanics.value,
                       options.reference_temperature,
                       options.traction_restriction ? &*options.traction_restriction : nullptr);
        if (!qoi)
            return {std::nullopt, "QoIs: " + qoi.error};
        std::optional<std::array<detail::CoupledGoalSplit, kQoiCount>> channels;
        const auto dwr = [&]() -> Result<DwrReport> {
            if (!mechanics.value->field.quadratic)
                return goal_estimates(mesh,
                                      heat_problem,
                                      mechanics_problem,
                                      *heat.value,
                                      *mechanics.value,
                                      *qoi.value);
            k2::Problem p;
            p.materials = mechanics_problem.materials;
            p.delta_temperature = mechanics_problem.delta_temperature;
            p.temperature_gradient = mechanics_problem.temperature_gradient;
            p.source = mechanics_problem.body_force;
            p.neumann = mechanics_problem.neumann;
            p.dirichlet = [&](const Vec3& x, std::size_t d) {
                return mechanics_problem.dirichlet(0, x, d);
            };
            auto split = detail::coupled_goal_split(
                mesh, heat_problem, p, *heat.value, *mechanics.value->field.quadratic, *qoi.value);
            if (!split)
                return {std::nullopt, split.error};
            channels = std::move(*split.value);
            DwrReport result;
            for (std::size_t q = 0; q < kQoiCount; ++q) {
                const auto& c = (*channels)[q];
                result.goal[q].eta = c.eta_thermal + c.eta_mechanical;
                for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
                    const double value = std::abs(c.thermal[e]) + std::abs(c.mechanical[e]);
                    result.goal[q].indicators.push_back(value * value);
                }
            }
            return {std::move(result), {}};
        }();
        if (!dwr)
            return {std::nullopt, "DWR: " + dwr.error};
        const auto rss = process_peak_rss_mib();
        if (!rss)
            return {std::nullopt, rss.error};
        LevelRecord record;
        record.qoi = qoi.value->value;
        record.counts = {mesh.cells.size(),
                         mechanics.value->free_dofs.size(),
                         mechanics.value->free_dofs.size()};
        record.peak_rss_mib = *rss.value;
        {
            cutcell_memory::MemScope history_memory_scope(
                cutcell_memory::MemCategory::TransferHistory);
            stop.history.push_back(record);
        }
        LoopLevel row;
        row.mechanics_solver = mechanics.value->solver_stats;
        row.mechanics_iterations = mechanics.value->iterations;
        row.mechanics_relative_residual = mechanics.value->relative_residual;
        row.level = level;
        row.leaves = background.leaves().size();
        row.cells = mesh.cells.size();
        row.merged = mesh.merged_count;
        row.isolated_small = mesh.isolated_small_count;
        row.heat_cvs = record.counts[0];
        row.mechanics_free_dofs = record.counts[1];
        row.qoi = record.qoi;
        const auto hottest = static_cast<std::size_t>(
            std::max_element(heat.value->field.nodal.begin(), heat.value->field.nodal.end()) -
            heat.value->field.nodal.begin());
        row.temperature_hotspot = mesh.vertices[hottest];
        row.hotspot_h = std::numeric_limits<double>::infinity();
        const auto hot_leaves = background.locate(
            row.temperature_hotspot, 1e-12 * norm(mesh.domain.upper - mesh.domain.lower));
        if (!hot_leaves)
            return {std::nullopt, hot_leaves.error};
        for (const auto& leaf : background.leaves())
            if (std::find(hot_leaves.value->begin(), hot_leaves.value->end(), leaf.id) !=
                hot_leaves.value->end())
                row.hotspot_h = std::min(row.hotspot_h, std::cbrt(volume(leaf.box)));
        row.heat_relative_residual = heat.value->relative_residual;
        row.temperature_relative_change =
            stop.history.size() > 1
                ? std::abs(record.qoi[0] - stop.history[stop.history.size() - 2].qoi[0]) /
                      std::abs(record.qoi[0])
                : std::numeric_limits<double>::quiet_NaN();
        if (options.thermal_diagnostics) {
            std::vector<double> reduced(heat.value->free_dofs.size());
            for (std::size_t i = 0; i < reduced.size(); ++i)
                reduced[i] = heat.value->field.nodal[heat.value->free_dofs[i]];
            const auto product = heat.value->matrix.multiply(reduced);
            std::vector<double> residual(reduced.size());
            for (std::size_t i = 0; i < reduced.size(); ++i)
                residual[i] = heat.value->rhs[i] - product[i];
            const auto correction = amg_cg(
                heat.value->matrix, residual, amg_space(mesh.vertices, heat.value->free_dofs, 1));
            if (!correction)
                return {std::nullopt, "thermal algebraic correction: " + correction.error};
            for (long double x : correction.value->x)
                row.heat_algebraic_correction =
                    std::max(row.heat_algebraic_correction, static_cast<double>(std::abs(x)));
            row.heat_correction_residual = correction.value->relative_residual;
        }
        row.interface_force = qoi.value->interface_force;
        row.interface_moment = qoi.value->interface_moment;
        row.peak_rss_mib = *rss.value;
        row.heat_balance = heat_eq.value->maximum_relative_residual;
        row.force_balance = mech_eq.value->maximum_relative_residual;
        row.moment_defect = mech_eq.value->maximum_moment_defect;
        const auto scales = qoi_scales(row.qoi, options.characteristic);
        if (!scales)
            return {std::nullopt, scales.error};
        for (std::size_t q = 0; q < kQoiCount; ++q) {
            row.eta[q] = dwr.value->goal[q].eta;
            row.rho[q] = row.eta[q] / (*scales.value)[q];
            stop.dwr_eta[q] = row.eta[q];
            std::vector<double> values;
            std::vector<std::size_t> counts;
            for (const auto& previous : stop.history) {
                values.push_back(previous.qoi[q]);
                counts.push_back(previous.counts[q]);
            }
            const auto cross = gci(values, counts, (*scales.value)[q], options.gci_policy[q]);
            if (cross)
                row.gci[q] = *cross.value;
        }
        report.stop = check_stop(stop);
        row.stop_reason = report.stop.reason;
        for (std::size_t q = 0; q < kQoiCount; ++q) {
            // check_stop may return after an earlier failing door. Obtain
            // each diagnostic door through that same unchanged implementation.
            auto one_goal = stop;
            for (auto& history : one_goal.history) {
                history.qoi.fill(history.qoi[q]);
                history.counts.fill(history.counts[q]);
            }
            one_goal.dwr_eta.fill(stop.dwr_eta[q]);
            one_goal.tol_rel.fill(options.tolerances[q]);
            one_goal.gci_policy.fill(options.gci_policy[q]);
            const auto diagnostic = check_stop(one_goal);
            row.window_max_change[q] = stop.history.size() < 3
                                           ? std::numeric_limits<double>::quiet_NaN()
                                           : diagnostic.doors[0].window_max_change;
            row.noise_floor[q] = diagnostic.doors[0].noise_floor;
            row.door_passed[q] = diagnostic.doors[0].passed;
            row.window_ratio[q] = std::numeric_limits<double>::quiet_NaN();
            row.window_class[q] =
                row.gci[q] ? (row.gci[q]->oscillatory ? "Stern" : "GCI") : "pending";
            if (stop.history.size() >= 3) {
                const auto n = stop.history.size();
                const double coarse = stop.history[n - 2].qoi[q] - stop.history[n - 3].qoi[q];
                const double fine = stop.history[n - 1].qoi[q] - stop.history[n - 2].qoi[q];
                row.window_ratio[q] =
                    coarse != 0 ? fine / coarse : std::numeric_limits<double>::infinity();
                if (!row.gci[q])
                    row.window_class[q] =
                        std::abs(fine) >= std::abs(coarse) ? "divergent" : "order_outside_range";
            }
        }
        row.wall_seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::vector<Request> requests;
        if (!report.stop.terminal_failure && !report.stop.converged &&
            level + 1 < options.maximum_levels) {
            // Mark by each goal's measured distance from its own tolerance. Include
            // the independent cross-check so an underestimated DWR cannot silence
            // a goal whose GCI/Stern door is still failing. Neither gate is changed.
            std::array<double, kQoiCount> demand{};
            for (std::size_t q = 0; q < kQoiCount; ++q)
                demand[q] = std::max(row.rho[q], row.gci[q] ? row.gci[q]->value : 0.) /
                            *options.tolerances[q];
            auto marking = goal_marking(mesh, *dwr.value, demand);
            if (!marking)
                return {std::nullopt, marking.error};
            requests = std::move(*marking.value);
        }
        if (options.thermal_diagnostics || !requests.empty()) {
            const auto thermal_marking = goal_marking(mesh, *dwr.value, {1, 0, 0});
            if (!thermal_marking)
                return {std::nullopt, thermal_marking.error};
            std::size_t intersect = 0;
            for (const auto& request : requests)
                if (std::any_of(thermal_marking.value->begin(),
                                thermal_marking.value->end(),
                                [&](const Request& t) { return t.id == request.id; }))
                    ++intersect;
            row.temperature_mark_fraction =
                requests.empty()
                    ? std::numeric_limits<double>::quiet_NaN()
                    : static_cast<double>(intersect) / static_cast<double>(requests.size());
            for (const auto& request : *thermal_marking.value)
                row.temperature_marks_hotspot =
                    row.temperature_marks_hotspot ||
                    std::find(hot_leaves.value->begin(), hot_leaves.value->end(), request.id) !=
                        hot_leaves.value->end();
        }
        if (observer)
            observer(row, mesh, *mechanics.value, *qoi.value, requests);
        if (std::getenv("CHIPCAE_CUTCELL_TRACE_MARKS")) {
            std::cout << "adaptive_marks L=" << level << " ids=";
            for (const auto& request : requests)
                std::cout << ' ' << request.id;
            std::cout << std::endl;
        }
        {
            cutcell_memory::MemScope history_memory_scope(
                cutcell_memory::MemCategory::TransferHistory);
            report.levels.push_back(row);
        }
        if (progress)
            progress(row);
        if (options.mechanics_order == 2) {
            std::cout << std::setprecision(10) << "k2_gate level=" << level;
            if (channels) {
                for (const auto name :
                     {" thermal_eta=", " mechanical_eta=", " thermal_eta_fraction="}) {
                    std::cout << name;
                    for (std::size_t q = 0; q < kQoiCount; ++q) {
                        if (q)
                            std::cout << '/';
                        const auto& c = (*channels)[q];
                        const double total = c.eta_thermal + c.eta_mechanical;
                        std::cout << (std::string_view(name) == " thermal_eta=" ? c.eta_thermal
                                      : std::string_view(name) == " mechanical_eta="
                                          ? c.eta_mechanical
                                      : total > 0 ? c.eta_thermal / total
                                                  : 0.);
                    }
                }
            }
            std::cout << " peak_rss_mib=" << row.peak_rss_mib << " RSS_bytes_per_DOF="
                      << static_cast<double>(row.peak_rss_mib) * 1048576 /
                             static_cast<double>(row.mechanics_free_dofs)
                      << " wall_seconds=" << row.wall_seconds
                      << " heat_assembly_solve_seconds=" << heat_seconds
                      << " heat_setup_seconds=" << heat.value->solver_stats.setup_seconds
                      << " heat_solve_seconds=" << heat.value->solver_stats.solve_seconds;
            for (std::size_t q = 0; q < kQoiCount; ++q)
                std::cout << " q=" << q << " rho=" << row.rho[q]
                          << " max_change=" << row.window_max_change[q]
                          << " noise_floor=" << row.noise_floor[q] << " R=" << row.window_ratio[q]
                          << " class=" << row.window_class[q] << " passed=" << row.door_passed[q];
            std::cout << " solver=" << row.mechanics_solver.solver
                      << " mech_iterations=" << row.mechanics_iterations
                      << " mech_true_residual=" << row.mechanics_relative_residual
                      << " reason=" << row.stop_reason << std::endl;
        }
        if (options.thermal_diagnostics) {
            std::cout << "temperature_diag level=" << level << " QT=" << row.qoi[0]
                      << " x=" << row.temperature_hotspot[0] << " y=" << row.temperature_hotspot[1]
                      << " z=" << row.temperature_hotspot[2] << " h=" << row.hotspot_h
                      << " QT_mark_fraction=" << row.temperature_mark_fraction
                      << " hotspot_covered=" << row.temperature_marks_hotspot
                      << " true_residual=" << row.heat_relative_residual
                      << " relative_change=" << row.temperature_relative_change
                      << " max_algebraic_correction_K=" << row.heat_algebraic_correction
                      << " correction_residual=" << row.heat_correction_residual << std::endl;
        }
        report.mesh = std::move(mesh);
        report.heat = std::move(*heat.value);
        report.mechanics = std::move(*mechanics.value);
        if (report.stop.terminal_failure)
            return {std::nullopt, report.stop.reason};
        if (report.stop.converged)
            return {std::move(report), {}};
        const double elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - loop_start).count();
        if (elapsed + 2 * row.wall_seconds > options.maximum_wall_seconds)
            return {std::nullopt,
                    "wall-time checkpoint after level " + std::to_string(level) + ": " +
                        report.stop.reason};
        if (level + 1 == options.maximum_levels)
            break;
        const auto refined = background.refine(requests);
        if (!refined)
            return {std::nullopt, "background refinement: " + refined.error};
    }
    return {std::nullopt,
            "level cap reached without check_stop convergence: " + report.stop.reason};
}
Result<LoopReport> run_loop(Background background,
                            const Geometry& geometry,
                            const HeatProblem& heat,
                            MechanicsProblem mechanics,
                            const LoopOptions& options,
                            const std::function<void(const LoopLevel&)>& progress,
                            const LoopObserver& observer) {
    return run_loop_impl(std::move(background),
                         geometry,
                         heat,
                         std::move(mechanics),
                         options,
                         progress,
                         observer,
                         {});
}
Result<LoopReport> detail::run_loop_with_transfer_audit(Background background,
                                                        const Geometry& geometry,
                                                        const HeatProblem& heat,
                                                        MechanicsProblem mechanics,
                                                        const LoopOptions& options,
                                                        const CoupledTransferAudit& audit,
                                                        const LoopObserver& observer) {
    return run_loop_impl(
        std::move(background), geometry, heat, std::move(mechanics), options, {}, observer, audit);
}
} // namespace chipcae::adapt::cutcell
