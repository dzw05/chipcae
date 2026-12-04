#include "chipcae/adapt/cutcell/indicators.hpp"
#include "chipcae/adapt/cutcell/quadrature.hpp"
#include "common.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <numeric>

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
Geometry geometry() {
    Geometry g;
    g.regions = {{1, {{{1, .2, .1}, .92}}}};
    return g;
}
Background background(unsigned n) {
    std::array<std::vector<double>, 3> seed;
    for (auto& v : seed)
        for (unsigned i = 0; i <= n; ++i)
            v.push_back(double(i) / n);
    auto b = Background::create({}, seed, 12000);
    test::require(bool(b), b.error.c_str());
    return *b.value;
}
HeatProblem problem() {
    HeatProblem p;
    p.materials = {{1, {1, 1, .3, 0}}};
    p.source = [](const Vec3& x, int) { return 3 * pi * pi * (exact(x) - 1); };
    p.dirichlet = [](std::size_t, const Vec3& x, std::size_t) -> std::optional<double> {
        for (double d : x)
            if (std::abs(d) < 1e-12 || std::abs(d - 1) < 1e-12)
                return exact(x);
        return std::nullopt;
    };
    p.neumann = [](const Vec3& x, const Vec3& n, int) { return dot(gradient(x), n); };
    return p;
}
std::array<double, 3> errors(const Mesh& m, const Solution& s) {
    double nodal = 0, volume = 0, energy = 0, q = -1;
    for (std::size_t e = 0; e < m.cells.size(); ++e) {
        const auto& c = m.cells[e];
        double sum = 0;
        for (auto v : c.vertices) {
            const double error = s.field.nodal[v] - exact(m.vertices[v]);
            sum += error * error;
            q = std::max(q, s.field.nodal[v] - 1);
        }
        nodal += c.volume * sum / static_cast<double>(c.vertices.size());
        volume += c.volume;
        energy += integrate_cell(m, e, [&](const Vec3& x) {
            const auto d = s.field.gradient[0][e] - gradient(x);
            return dot(d, d);
        });
    }
    return {std::sqrt(nodal / volume), std::sqrt(energy), std::abs(q - 1)};
}
GoalEstimate estimate(const Mesh& m, const HeatProblem& p, const Solution& s) {
    std::size_t vmax = 0;
    double maximum = -1e100;
    for (const auto& c : m.cells)
        for (auto v : c.vertices)
            if (s.field.nodal[v] > maximum) {
                vmax = v;
                maximum = s.field.nodal[v];
            }
    const auto load = regularised_point_load(m, vmax, 1, 0);
    auto goal = heat_goal_estimate(m, p, s, load);
    test::require(bool(goal), goal.error.c_str());
    return *goal.value;
}
} // namespace
int main() {
    try {
        // Unit square with an extra hanging midpoint on its bottom edge.
        // For nodal x^2: vertex mean=9/20, grad Pi_F=(1,1/8),
        // vertex centroid=(1/2,2/5), hence int_F z_h=37/80.
        Mesh face_mesh;
        face_mesh.vertices = {{0, 0, 0}, {.5, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
        Face hanging;
        hanging.vertices = {0, 1, 2, 3, 4};
        hanging.normal = {0, 0, 1};
        hanging.area = 1;
        hanging.centroid = {.5, .5, 0};
        chipcae::adapt::cutcell::Field face_field;
        face_field.nodal = {0, .25, 1, 1, 0};
        const double discrete_integral = integrate_face_field(face_mesh, hanging, face_field);
        test::require(std::abs(discrete_integral - 37. / 80) < 1e-13,
                      "enhanced hanging-face adjoint integral");
        const double enriched_integral =
            integrate_face(face_mesh, hanging, [](const Vec3& x) { return x[0] * x[0]; });
        test::require(std::abs(enriched_integral - discrete_integral + 31. / 240) < 1e-13,
                      "quadratic DWR face defect integral");
        // Analytic quadratic integral on a tilted cut, including merged/nonconvex elements.
        Geometry qg;
        qg.domain = {{-1, -1, 0}, {1, 1, 1}};
        qg.regions = {{1, {{{1, 0, .2}, .8}}}};
        const std::array<std::vector<double>, 3> seed{{{-1, 0, 1}, {-1, 0, 1}, {0, .5, 1}}};
        auto qb = Background::create(qg.domain, seed, 100);
        test::require(bool(qb), qb.error.c_str());
        auto qm = build_mesh(*qb.value, qg);
        test::require(bool(qm), qm.error.c_str());
        double integral = 0;
        for (std::size_t e = 0; e < qm.value->cells.size(); ++e)
            integral += integrate_cell(*qm.value, e, [](const Vec3& x) { return x[2] * x[2]; });
        test::require(std::abs(integral - 1.1) < 1e-12,
                      "exact quadratic integration over merged cut pieces");
        const auto qprojection = projections(*qm.value);
        test::require(bool(qprojection), qprojection.error.c_str());
        std::vector<double> quadratic_values(qm.value->vertices.size());
        const auto quadratic_exact = [](const Vec3& x) {
            return 2 + x[0] - .2 * x[1] + .4 * x[2] + x[0] * x[0] + .3 * x[1] * x[1] +
                   .7 * x[2] * x[2] + .2 * x[0] * x[1] - .1 * x[1] * x[2] + .5 * x[0] * x[2];
        };
        for (std::size_t v = 0; v < quadratic_values.size(); ++v)
            quadratic_values[v] = quadratic_exact(qm.value->vertices[v]);
        const auto quadratic_field =
            project_field(*qm.value, *qprojection.value, quadratic_values, 1);
        const auto fitted = enrich(*qm.value, quadratic_field);
        test::require(bool(fitted), fitted.error.c_str());
        for (std::size_t e = 0; e < qm.value->cells.size(); ++e)
            test::require(std::abs((*fitted.value)[e][0](qm.value->cells[e].centroid) -
                                   quadratic_exact(qm.value->cells[e].centroid)) < 1e-10,
                          "quadratic patch fit must reproduce every quadratic coefficient");
        const auto p = problem();
        const auto g = geometry();
        std::vector<std::array<double, 3>> error;
        std::cout << std::setprecision(10)
                  << "uniform n cells L2_nodal H1 QoI_error DWR_eta balance peak_RSS_MiB seconds\n";
        for (unsigned n : {4U, 8U, 16U}) {
            const auto start = std::chrono::steady_clock::now();
            const auto bg = background(n);
            auto m = build_mesh(bg, g);
            test::require(bool(m), m.error.c_str());
            auto s = solve_heat(*m.value, p);
            test::require(bool(s), s.error.c_str());
            error.push_back(errors(*m.value, *s.value));
            const auto eq = heat_balance(*m.value, p, *s.value);
            test::require(bool(eq), eq.error.c_str());
            test::require(eq.value->maximum_relative_residual < 1e-12, "MMS cell power balance");
            const auto goal = estimate(*m.value, p, *s.value);
            test::require(std::isfinite(goal.eta) && goal.eta > 0,
                          "MMS DWR must be finite and nonzero");
            const auto rss = process_peak_rss_mib();
            test::require(bool(rss) && *rss.value < 2048, "MMS memory cap");
            const auto& e = error.back();
            std::cout
                << n << ' ' << m.value->cells.size() << ' ' << e[0] << ' ' << e[1] << ' ' << e[2]
                << ' ' << goal.eta << ' ' << eq.value->maximum_relative_residual << ' '
                << *rss.value << ' '
                << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                << '\n';
        }
        const double l2_order = std::log2(error[1][0] / error[2][0]),
                     h1_order = std::log2(error[1][1] / error[2][1]);
        std::cout << "finest observed L2=" << l2_order << " energy=" << h1_order << '\n';
        test::require(l2_order >= 1.7, "MMS finest-pair nodal L2 order < 1.7");
        test::require(h1_order >= .85, "MMS finest-pair energy order < 0.85");
        auto bg = background(4);
        std::vector<double> values;
        std::vector<std::size_t> counts;
        std::cout << "adaptive level leaves cells QoI DWR_eta rho GCI true_QoI_error\n";
        for (unsigned level = 0; level < 4; ++level) {
            auto m = build_mesh(bg, g);
            test::require(bool(m), m.error.c_str());
            auto s = solve_heat(*m.value, p);
            test::require(bool(s), s.error.c_str());
            const auto e = errors(*m.value, *s.value);
            const auto goal = estimate(*m.value, p, *s.value);
            double q = -1;
            for (const auto& c : m.value->cells)
                for (auto v : c.vertices)
                    q = std::max(q, s.value->field.nodal[v] - 1);
            values.push_back(q);
            counts.push_back(m.value->cells.size());
            const auto cross = gci(values, counts, 1, test::gci_policy());
            std::cout << level << ' ' << bg.leaves().size() << ' ' << counts.back() << ' ' << q
                      << ' ' << goal.eta << ' ' << goal.eta / std::abs(q) << ' ';
            if (cross)
                std::cout << cross.value->value;
            else
                std::cout << "pending(" << cross.error << ')';
            std::cout << ' ' << e[2] << '\n';
            if (level == 3)
                break;
            std::map<std::uint64_t, double> leaf_eta;
            for (std::size_t cell = 0; cell < m.value->cells.size(); ++cell)
                for (auto leaf : m.value->cells[cell].leaves)
                    leaf_eta[leaf] += goal.indicators[cell] /
                                      static_cast<double>(m.value->cells[cell].leaves.size());
            std::vector<double> eta;
            for (const auto& l : bg.leaves())
                eta.push_back(leaf_eta[l.id]);
            const auto marked = doerfler(eta, .5);
            test::require(bool(marked), marked.error.c_str());
            std::vector<Request> requests;
            for (auto i : *marked.value)
                requests.push_back({bg.leaves()[i].id, Split::Octree});
            const auto refined = bg.refine(requests);
            test::require(bool(refined), refined.error.c_str());
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
