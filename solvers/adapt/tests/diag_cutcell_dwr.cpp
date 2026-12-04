#include "chipcae/adapt/cutcell/indicators.hpp"
#include "chipcae/adapt/cutcell/quadrature.hpp"
#include "common.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <numbers>

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
namespace {
constexpr double pi = std::numbers::pi;
double exact(const Vec3& x) {
    return 1 + std::sin(pi * x[0]) * std::sin(pi * x[1]) * std::sin(pi * x[2]);
}
Vec3 gradient(const Vec3& x) {
    return {pi * std::cos(pi * x[0]) * std::sin(pi * x[1]) * std::sin(pi * x[2]),
            pi * std::sin(pi * x[0]) * std::cos(pi * x[1]) * std::sin(pi * x[2]),
            pi * std::sin(pi * x[0]) * std::sin(pi * x[1]) * std::cos(pi * x[2])};
}
Background background(unsigned n) {
    std::array<std::vector<double>, 3> seed;
    for (auto& axis : seed)
        for (unsigned i = 0; i <= n; ++i)
            axis.push_back(double(i) / n);
    auto bg = Background::create({}, seed, 12000);
    test::require(bool(bg), bg.error.c_str());
    return *bg.value;
}
void report(const char* study,
            unsigned level,
            Background& bg,
            const Geometry& g,
            const HeatProblem& p,
            bool mark_after) {
    const auto start = std::chrono::steady_clock::now();
    const auto mesh = build_mesh(bg, g);
    test::require(bool(mesh), mesh.error.c_str());
    const auto& m = *mesh.value;
    const auto s = solve_heat(m, p);
    test::require(bool(s), s.error.c_str());
    std::size_t vmax = 0;
    double q = -1;
    for (const auto& c : m.cells)
        for (auto v : c.vertices)
            if (s.value->field.nodal[v] - 1 > q) {
                q = s.value->field.nodal[v] - 1;
                vmax = v;
            }
    const auto legacy = heat_goal_estimate(m, p, *s.value, regularised_point_load(m, vmax, 1, 0));
    test::require(bool(legacy), legacy.error.c_str());
    const auto old_dual = solve_adjoint(m, *s.value, regularised_point_load(m, vmax, 1, 0));
    test::require(bool(old_dual), old_dual.error.c_str());
    const auto old_fit = enrich(m, *old_dual.value);
    test::require(bool(old_fit), old_fit.error.c_str());
    double old_weight_max = 0;
    for (std::size_t e = 0; e < m.cells.size(); ++e)
        for (auto vertex : m.cells[e].vertices)
            old_weight_max = std::max(old_weight_max,
                                      std::abs((*old_fit.value)[e][0](m.vertices[vertex]) -
                                               old_dual.value->nodal[vertex]));
    const auto rich = enriched_heat_max(m, p, *s.value);
    test::require(bool(rich), rich.error.c_str());
    const auto rss = process_peak_rss_mib();
    test::require(bool(rss), rss.error.c_str());
    const double error = std::abs(q - 1);
    std::cout << study << ' ' << level << ' ' << m.cells.size() << ' ' << s.value->free_dofs.size()
              << ' ' << q << ' ' << error << ' ' << legacy.value->eta << ' '
              << rich.value->estimate.eta << ' ' << legacy.value->eta / error << ' '
              << rich.value->estimate.eta / error << ' ' << rich.value->fine_cells << ' '
              << rich.value->fine_free_dofs << ' ' << rich.value->weight_norm << ' '
              << rich.value->residual_pairing << ' ' << rich.value->coarse_consistency << ' '
              << rich.value->transfer_correction << ' ' << rich.value->data_oscillation << ' '
              << old_weight_max << ' ' << *rss.value << ' '
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
              << std::endl;
    // Same pre-change schedule permits a paired comparison at identical cells.
    // A second study then uses the new indicators to exercise the production policy.
    const auto& indicator = mark_after ? rich.value->estimate.indicators : legacy.value->indicators;
    std::map<std::uint64_t, double> per_leaf;
    for (std::size_t e = 0; e < m.cells.size(); ++e)
        for (auto leaf : m.cells[e].leaves)
            per_leaf[leaf] += indicator[e] / static_cast<double>(m.cells[e].leaves.size());
    std::vector<double> values;
    for (const auto& leaf : bg.leaves())
        values.push_back(per_leaf[leaf.id]);
    const auto marked = doerfler(values, .5);
    test::require(bool(marked), marked.error.c_str());
    std::vector<Request> requests;
    for (auto i : *marked.value)
        requests.push_back({bg.leaves()[i].id, Split::Octree});
    if (level < 3 && std::string(study) != "uniform") {
        const auto refined = bg.refine(requests);
        test::require(bool(refined), refined.error.c_str());
    }
}
} // namespace
int main() {
    try {
        Geometry g;
        g.regions = {{1, {{{1, .2, .1}, .92}}}};
        HeatProblem p;
        p.materials = {{1, {1, 1, .3, 0}}};
        p.source = [](const Vec3& x, int) { return 3 * pi * pi * (exact(x) - 1); };
        p.dirichlet = [](std::size_t, const Vec3& x, std::size_t) -> std::optional<double> {
            for (double v : x)
                if (std::abs(v) < 1e-12 || std::abs(v - 1) < 1e-12)
                    return exact(x);
            return std::nullopt;
        };
        p.neumann = [](const Vec3& x, const Vec3& n, int) { return dot(gradient(x), n); };
        std::cout
            << std::setprecision(10)
            << "study level cells free_dofs Q true_error eta_before eta_after I_before I_after "
               "dual_cells dual_dofs weight_norm R_weight R_consistency transfer data_osc "
               "old_weight_max peak_MiB "
               "seconds\n";
        for (unsigned n : {4U, 8U, 16U}) {
            auto bg = background(n);
            report("uniform", n, bg, g, p, false);
        }
        for (bool after : {false, true}) {
            auto bg = background(4);
            for (unsigned level = 0; level < 4; ++level)
                report(after ? "adaptive_new" : "adaptive_paired", level, bg, g, p, after);
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
