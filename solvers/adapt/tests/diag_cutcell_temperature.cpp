#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
using namespace package_study;
int main(int argc, char** argv) {
    try {
        test::require(argc == 2, "usage: temperature uniform|adaptive");
        Fixture f;
        std::cout << std::setprecision(12);
        if (std::string(argv[1]) == "adaptive") {
            f.options.mechanics_order = 1;
            f.options.thermal_diagnostics = true;
            f.options.maximum_levels = 20;
            const auto result = run_loop(f.background, f.geometry, f.heat, f.mechanics, f.options);
            std::cout << "adaptive_result=" << bool(result) << " reason=" << result.error << '\n';
            return 0; // diagnostic reports a red gate; registered product remains fail-closed
        }
        test::require(std::string(argv[1]) == "uniform", "unknown temperature diagnostic");
        std::vector<double> values;
        std::vector<std::size_t> counts;
        for (unsigned level = 0; level <= 3; ++level) {
            const auto start = std::chrono::steady_clock::now();
            const auto mesh = build_mesh(f.background, f.geometry);
            test::require(bool(mesh), mesh.error.c_str());
            const auto heat = solve_heat(*mesh.value, f.heat);
            test::require(bool(heat), heat.error.c_str());
            const auto v = static_cast<std::size_t>(
                std::max_element(heat.value->field.nodal.begin(), heat.value->field.nodal.end()) -
                heat.value->field.nodal.begin());
            const double rise = heat.value->field.nodal[v] - 293.15;
            values.push_back(rise);
            counts.push_back(mesh.value->cells.size());
            const auto rss = process_peak_rss_mib();
            test::require(bool(rss), rss.error.c_str());
            std::cout
                << "uniform_heat level=" << level << " cells=" << mesh.value->cells.size()
                << " QT=" << rise << " x=" << mesh.value->vertices[v][0]
                << " y=" << mesh.value->vertices[v][1] << " z=" << mesh.value->vertices[v][2]
                << " true_residual=" << heat.value->relative_residual << " peakMiB=" << *rss.value
                << " seconds="
                << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (level >= 2) {
                const double coarse = values[level - 1] - values[level - 2],
                             fine = values[level] - values[level - 1];
                std::cout << " raw_difference_order="
                          << std::log(std::abs(coarse / fine)) / std::log(2.)
                          << " monotone=" << (coarse * fine > 0);
                const auto order = gci(values, counts, rise, f.options.gci_policy[0]);
                if (order)
                    std::cout << " observed_p=" << order.value->observed_order;
                else
                    std::cout << " order_reason=" << order.error;
            }
            std::cout << std::endl;
            if (level < 3) {
                std::vector<Request> requests;
                for (const auto& leaf : f.background.leaves())
                    requests.push_back({leaf.id, Split::Octree});
                test::require(bool(f.background.refine(requests)),
                              "uniform temperature refinement");
            }
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
