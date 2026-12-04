#include "chipcae/adapt/cutcell/vem2.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <limits>

using namespace package_study;
namespace {
struct History {
    std::vector<double> values;
    std::vector<std::size_t> counts;
};
void window(History& history,
            double value,
            std::size_t count,
            double eta,
            const Fixture& f,
            std::string_view name) {
    history.values.push_back(value);
    history.counts.push_back(count);
    StopInput input;
    input.characteristic = f.options.characteristic;
    input.tol_rel.fill(.01);
    input.gci_policy.fill(f.options.gci_policy[0]);
    input.dwr_eta.fill(eta);
    for (std::size_t i = 0; i < history.values.size(); ++i) {
        LevelRecord record;
        record.qoi.fill(history.values[i]);
        record.counts.fill(history.counts[i]);
        input.history.push_back(record);
    }
    const auto stop = check_stop(input);
    const auto cross = gci(history.values, history.counts, 1, f.options.gci_policy[0]);
    const auto n = history.values.size();
    const double delta =
        n > 1 ? value - history.values[n - 2] : std::numeric_limits<double>::quiet_NaN();
    const double ratio = n > 2 ? delta / (history.values[n - 2] - history.values[n - 3])
                               : std::numeric_limits<double>::quiet_NaN();
    const auto category = cross        ? (cross.value->oscillatory ? "Stern" : "GCI")
                          : n < 3      ? "pending"
                          : ratio >= 1 ? "divergent"
                                       : "order_outside_range";
    std::cout << ' ' << name << '=' << value << " delta_" << name << '=' << delta << " R_" << name
              << '=' << ratio << " class_" << name << '=' << category << " floor_" << name << '='
              << stop.doors[0].noise_floor << " passed_" << name << '=' << stop.doors[0].passed;
}
double theta(const Mesh& mesh, const Solution& heat, const Fixture& f) {
    double sum = 0;
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& c = mesh.cells[e];
        const auto& material = f.heat.materials.at(c.material);
        sum += c.volume * material.expansion * material.young / (1 - 2 * material.poisson) *
               (heat.field.value(e, heat.projection[e], c.centroid) - 293.15);
    }
    return sum;
}
void output(unsigned level,
            const Mesh& mesh,
            const Solution& heat,
            double eta,
            const Fixture& f,
            History& temperature,
            History& weighted,
            std::string_view path) {
    std::size_t hottest = 0;
    double maximum = -1e100;
    for (const auto& cell : mesh.cells)
        for (auto vertex : cell.vertices)
            if (heat.field.nodal[vertex] > maximum) {
                maximum = heat.field.nodal[vertex];
                hottest = vertex;
            }
    double h = 1e100;
    for (const auto& cell : mesh.cells)
        if (std::binary_search(cell.vertices.begin(), cell.vertices.end(), hottest))
            h = std::min(h, std::cbrt(cell.background_volume));
    const auto rss = process_peak_rss_mib();
    test::require(bool(rss) && *rss.value < kMaximumPeakRssMiB, "heat diagnostic RSS guard");
    std::cout << std::setprecision(17) << "heat_package path=" << path << " L=" << level
              << " cells=" << mesh.cells.size() << " DOF=" << heat.free_dofs.size();
    window(temperature, maximum - 293.15, mesh.cells.size(), eta, f, "QT");
    // Theta is report-only; eta=0 here does not certify its error estimator.
    window(weighted, theta(mesh, heat, f), mesh.cells.size(), 0, f, "Theta");
    std::cout << " Theta_eta=unmeasured hotspot=" << mesh.vertices[hottest][0] << ','
              << mesh.vertices[hottest][1] << ',' << mesh.vertices[hottest][2] << " h=" << h
              << " etaT=" << eta << " peakMiB=" << *rss.value << std::endl;
}
} // namespace
int main() {
    try {
        Fixture f;
        History temperature, weighted;
        std::string path = std::getenv("CHIPCAE_CUTCELL_HEAT_PATH")
                               ? std::getenv("CHIPCAE_CUTCELL_HEAT_PATH")
                               : "UNIFORM";
        for (auto& c : path)
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        test::require(path == "UNIFORM" || path == "HEAT" || path == "COUPLED",
                      "unknown heat diagnostic path");
        if (path == "COUPLED") {
            f.options.maximum_levels = 7;
            const auto report = run_loop(f.background,
                                         f.geometry,
                                         f.heat,
                                         f.mechanics,
                                         f.options,
                                         {},
                                         [&](const LoopLevel& row,
                                             const Mesh& mesh,
                                             const Solution&,
                                             const QoiValues&,
                                             std::span<const Request> marked) {
                                             const auto heat = solve_heat(mesh, f.heat);
                                             test::require(bool(heat), heat.error.c_str());
                                             output(static_cast<unsigned>(row.level),
                                                    mesh,
                                                    *heat.value,
                                                    row.eta[0],
                                                    f,
                                                    temperature,
                                                    weighted,
                                                    path);
                                             std::cout << "heat_coupled_marks L=" << row.level
                                                       << " ids=";
                                             for (const auto& request : marked)
                                                 std::cout << ' ' << request.id;
                                             std::cout << std::endl;
                                         });
            test::require(temperature.values.size() >= 3, "coupled heat diagnostic lacks L0-L2");
            std::cout << "measured_gate_d=" << (report ? "GREEN" : "RED")
                      << " reason=" << report.error << std::endl;
            return 0;
        }
        const unsigned last = path == "UNIFORM" ? 3 : 6;
        for (unsigned level = 0; level <= last; ++level) {
            const auto mesh = build_mesh(f.background, f.geometry);
            test::require(bool(mesh), mesh.error.c_str());
            const auto heat = solve_heat(*mesh.value, f.heat);
            test::require(bool(heat), heat.error.c_str());
            std::optional<EnrichedHeatGoal> goal;
            if (path == "HEAT") {
                auto result = enriched_heat_max(*mesh.value, f.heat, *heat.value);
                test::require(bool(result), result.error.c_str());
                goal = std::move(*result.value);
            }
            output(level,
                   *mesh.value,
                   *heat.value,
                   goal ? goal->estimate.eta : 0,
                   f,
                   temperature,
                   weighted,
                   path);
            if (level == last)
                break;
            std::vector<Request> requests;
            if (goal) {
                DwrReport report;
                for (auto& channel : report.goal)
                    channel.indicators.assign(mesh.value->cells.size(), 0);
                report.goal[0] = goal->estimate;
                const auto marks = goal_marking(*mesh.value, report, {1, 0, 0});
                test::require(bool(marks), marks.error.c_str());
                requests = *marks.value;
            } else {
                for (const auto& leaf : f.background.leaves())
                    requests.push_back({leaf.id, Split::Octree});
            }
            const auto refined = f.background.refine(requests);
            test::require(bool(refined), refined.error.c_str());
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
