#include "chipcae/adapt/cutcell/loop.hpp"

#include <algorithm>
#include <chrono>
#include <numeric>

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

Result<LoopReport> run_loop(Background background,
                            const Geometry& geometry,
                            const HeatProblem& heat_problem,
                            MechanicsProblem mechanics_problem,
                            const LoopOptions& options,
                            const std::function<void(const LoopLevel&)>& progress,
                            const LoopObserver& observer) {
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
        auto heat = solve_heat(mesh, heat_problem, heat_warm);
        if (!heat)
            return {std::nullopt, "heat solve: " + heat.error};
        mechanics_problem.delta_temperature.resize(mesh.cells.size());
        for (std::size_t e = 0; e < mesh.cells.size(); ++e)
            mechanics_problem.delta_temperature[e] =
                heat.value->field.value(e, heat.value->projection[e], mesh.cells[e].centroid) -
                options.reference_temperature;
        auto mechanics = solve_mechanics(mesh, mechanics_problem, mechanics_warm);
        if (!mechanics)
            return {std::nullopt, "mechanics solve: " + mechanics.error};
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
        const auto dwr = goal_estimates(
            mesh, heat_problem, mechanics_problem, *heat.value, *mechanics.value, *qoi.value);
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
        stop.history.push_back(record);
        LoopLevel row;
        row.level = level;
        row.leaves = background.leaves().size();
        row.cells = mesh.cells.size();
        row.merged = mesh.merged_count;
        row.isolated_small = mesh.isolated_small_count;
        row.heat_cvs = record.counts[0];
        row.mechanics_free_dofs = record.counts[1];
        row.qoi = record.qoi;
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
        if (observer)
            observer(row, mesh, *mechanics.value, *qoi.value, requests);
        report.levels.push_back(row);
        if (progress)
            progress(row);
        report.mesh = std::move(mesh);
        report.heat = std::move(*heat.value);
        report.mechanics = std::move(*mechanics.value);
        if (report.stop.terminal_failure)
            return {std::nullopt, report.stop.reason};
        if (report.stop.converged)
            return {std::move(report), {}};
        if (level + 1 == options.maximum_levels)
            break;
        const auto refined = background.refine(requests);
        if (!refined)
            return {std::nullopt, "background refinement: " + refined.error};
    }
    return {std::nullopt,
            "level cap reached without check_stop convergence: " + report.stop.reason};
}
} // namespace chipcae::adapt::cutcell
