#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "cutcell_fine_operator.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <limits>
using namespace package_study;
namespace {
constexpr Vec3 tg{200, -100, 2000};
double analytical_temperature(const Vec3& x) {
    return 2 + dot(tg, x);
}
void window(std::vector<LevelRecord>& history, std::size_t q, double eta, const Fixture& f) {
    StopInput stop;
    stop.characteristic = f.options.characteristic;
    stop.tol_rel.fill(f.options.tolerances[q]);
    stop.gci_policy.fill(f.options.gci_policy[q]);
    stop.dwr_eta.fill(eta);
    std::vector<double> values;
    std::vector<std::size_t> counts;
    for (const auto& h : history) {
        auto r = h;
        r.qoi.fill(h.qoi[q]);
        r.counts.fill(h.counts[q]);
        stop.history.push_back(r);
        values.push_back(h.qoi[q]);
        counts.push_back(h.counts[q]);
    }
    const auto report = check_stop(stop);
    const auto cross = gci(values, counts, 1, f.options.gci_policy[q]);
    const auto n = values.size();
    const double delta =
        n > 1 ? values[n - 1] - values[n - 2] : std::numeric_limits<double>::quiet_NaN();
    const double ratio =
        n > 2 ? delta / (values[n - 2] - values[n - 3]) : std::numeric_limits<double>::quiet_NaN();
    std::cout << " q=" << q << " delta=" << delta << " R=" << ratio << " class="
              << (cross        ? (cross.value->oscillatory ? "Stern" : "GCI")
                  : n < 3      ? "pending"
                  : ratio >= 1 ? "divergent"
                               : "order_outside_range")
              << " passed=" << report.doors[0].passed << " floor=" << report.doors[0].noise_floor;
}
} // namespace
int main() {
    try {
        Fixture f;
        std::string path = std::getenv("CHIPCAE_CUTCELL_MECH_PATH")
                               ? std::getenv("CHIPCAE_CUTCELL_MECH_PATH")
                               : "UNIFORM";
        for (auto& c : path)
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        test::require(path == "UNIFORM" || path == "ADAPTIVE", "unknown mechanical path");
        std::vector<LevelRecord> history;
        Mesh previous;
        Solution old;
        const auto run_start = std::chrono::steady_clock::now();
        const unsigned last = path == "UNIFORM" ? 2 : 6;
        for (unsigned level = 0; level <= last; ++level) {
            const auto start = std::chrono::steady_clock::now();
            auto built = build_mesh(f.background, f.geometry);
            test::require(bool(built), built.error.c_str());
            auto& m = *built.value;
            std::vector<double> warm;
            if (!previous.cells.empty()) {
                const auto t = transfer(previous, old, m);
                test::require(bool(t), t.error.c_str());
                warm = *t.value;
                previous = Mesh{};
                old = Solution{};
            }
            auto p = f.mechanics;
            p.temperature_gradient.assign(m.cells.size(), tg);
            for (const auto& c : m.cells)
                p.delta_temperature.push_back(analytical_temperature(c.centroid));
            // The thermal load is evaluated from this affine analytic function,
            // exactly at volume/face quadrature points by the production operator.
            const auto projected = projections(m);
            test::require(bool(projected), projected.error.c_str());
            Solution heat;
            heat.projection = *projected.value;
            std::vector<double> nodal(m.vertices.size());
            for (std::size_t v = 0; v < nodal.size(); ++v)
                nodal[v] = 293.15 + analytical_temperature(m.vertices[v]);
            heat.field = project_field(m, heat.projection, nodal, 1);
            auto state = k2::mechanics_state(m, p, warm);
            test::require(bool(state), state.error.c_str());
            const auto q = quantities(
                m, f.heat, p, heat, *state.value, 293.15, &*f.options.traction_restriction);
            test::require(bool(q), q.error.c_str());
            const auto residual = k2::detail::mechanical_goal_residual(
                m, p, *state.value->field.quadratic, q.value->derivative[1]);
            test::require(bool(residual), residual.error.c_str());
            DwrReport dwr;
            for (auto& goal : dwr.goal)
                goal.indicators.assign(m.cells.size(), 0);
            for (std::size_t e = 0; e < m.cells.size(); ++e) {
                const double r = (*residual.value)[e];
                dwr.goal[1].eta += std::abs(r);
                dwr.goal[1].indicators[e] = r * r;
            }
            const auto rss = process_peak_rss_mib();
            test::require(bool(rss) && *rss.value < 15360, "mechanical diagnostic memory guard");
            LevelRecord record;
            record.qoi = q.value->value;
            record.counts = {
                m.cells.size(), state.value->free_dofs.size(), state.value->free_dofs.size()};
            record.peak_rss_mib = *rss.value;
            history.push_back(record);
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            std::cout << std::setprecision(17) << "mech_package path=" << path << " L=" << level
                      << " cells=" << m.cells.size() << " DOF=" << record.counts[1]
                      << " Qwarp=" << record.qoi[1] << " Qtrac=" << record.qoi[2]
                      << " etaM=" << dwr.goal[1].eta;
            window(history, 1, dwr.goal[1].eta, f);
            window(history, 2, 0, f);
            std::cout << " traction_eta=unmeasured iterations=" << state.value->iterations
                      << " residual=" << state.value->relative_residual << " peakMiB=" << *rss.value
                      << " seconds=" << seconds << std::endl;
            const double elapsed =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - run_start).count();
            if (level == last || elapsed + 2 * seconds > 540) {
                test::require(history.size() >= 3, "mechanics diagnostic lacks L0-L2");
                break;
            }
            std::vector<Request> requests;
            if (path == "UNIFORM") {
                for (const auto& leaf : f.background.leaves())
                    requests.push_back({leaf.id, Split::Octree});
            } else {
                const auto marks = goal_marking(m, dwr, {0, 1, 0});
                test::require(bool(marks), marks.error.c_str());
                requests = *marks.value;
                previous = std::move(m);
                old = std::move(*state.value);
            }
            const auto refined = f.background.refine(requests);
            test::require(bool(refined), refined.error.c_str());
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
