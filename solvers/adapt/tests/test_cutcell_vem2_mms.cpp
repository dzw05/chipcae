#include "chipcae/adapt/cutcell/vem2.hpp"
#include "chipcae/adapt/stop.hpp"
#include "common.hpp"

#include <chrono>
#include <iomanip>

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
namespace {
double exact(const Vec3& x) {
    return 1 + x[0] * x[0] * x[0] + x[1] * x[1] * x[1] + x[2] * x[2] * x[2] + x[0] * x[1] * x[2];
}
Vec3 gradient(const Vec3& x) {
    return {3 * x[0] * x[0] + x[1] * x[2],
            3 * x[1] * x[1] + x[0] * x[2],
            3 * x[2] * x[2] + x[0] * x[1]};
}
} // namespace
int main() {
    try {
        std::vector<std::array<double, 4>> errors;
        std::cout << std::setprecision(12);
        for (unsigned n : {2U, 4U, 8U}) {
            Geometry g;
            g.regions = {{1, {{{1, .2, .1}, .92}}}};
            std::array<std::vector<double>, 3> seed;
            for (auto& axis : seed)
                for (unsigned i = 0; i <= n; ++i)
                    axis.push_back(double(i) / n);
            auto bg = Background::create({}, seed, 10000);
            test::require(bool(bg), bg.error.c_str());
            const auto mesh = build_mesh(*bg.value, g);
            test::require(bool(mesh), mesh.error.c_str());
            k2::Problem p;
            p.materials = {{1, {}}};
            p.dirichlet = [](const Vec3& x, std::size_t) -> std::optional<double> {
                for (double d : x)
                    if (std::abs(d) < 1e-12 || std::abs(d - 1) < 1e-12)
                        return exact(x);
                return std::nullopt;
            };
            p.source = [](const Vec3& x, int) { return Vec3{-6 * (x[0] + x[1] + x[2]), 0, 0}; };
            p.neumann = [](const Vec3& x, const Vec3& normal, int) {
                return Vec3{dot(gradient(x), normal), 0, 0};
            };
            const auto start = std::chrono::steady_clock::now();
            const auto s = k2::solve_heat(*mesh.value, p);
            test::require(bool(s), s.error.c_str());
            std::vector<double> nodal(mesh.value->vertices.size());
            double qoi_error = 0;
            bool sampled = false;
            for (std::size_t i = 0; i < s.value->dofs.size(); ++i) {
                const auto& dof = s.value->dofs[i];
                if (dof.kind != k2::DofKind::Vertex)
                    continue;
                nodal[dof.entity] = s.value->values[i];
                if (norm(dof.point - Vec3{.5, .5, .5}) < 1e-12) {
                    qoi_error = std::abs(s.value->values[i] - 1.5);
                    sampled = true; // analytic T(.5,.5,.5)=1+3/8+1/8
                }
            }
            test::require(sampled, "fixed interior point QoI vertex missing");
            double nodal_l2 = 0, measure = 0;
            for (const auto& cell : mesh.value->cells) {
                double sum = 0;
                for (auto v : cell.vertices) {
                    const double delta = nodal[v] - exact(mesh.value->vertices[v]);
                    sum += delta * delta;
                }
                nodal_l2 += cell.volume * sum / static_cast<double>(cell.vertices.size());
                measure += cell.volume;
            }
            double l2 = 0, h1 = 0;
            for (std::size_t e = 0; e < mesh.value->cells.size(); ++e) {
                l2 += k2::integrate_cell(*mesh.value, e, [&](const Vec3& x) {
                    const double d = s.value->cells[e].value(x) - exact(x);
                    return d * d;
                });
                h1 += k2::integrate_cell(*mesh.value, e, [&](const Vec3& x) {
                    const auto d = s.value->cells[e].gradient(x) - gradient(x);
                    return dot(d, d);
                });
            }
            errors.push_back(
                {std::sqrt(l2), std::sqrt(h1), std::sqrt(nodal_l2 / measure), qoi_error});
            const auto rss = process_peak_rss_mib();
            test::require(bool(rss) && *rss.value < 2048, "quadratic MMS memory ceiling");
            std::cout
                << "k2 heat MMS n=" << n << " cells=" << mesh.value->cells.size()
                << " dofs=" << s.value->dofs.size() << " free=" << s.value->free_dofs
                << " L2=" << errors.back()[0] << " H1=" << errors.back()[1]
                << " nodal_L2=" << errors.back()[2] << " QoI_error=" << errors.back()[3]
                << " peakMiB=" << *rss.value << " seconds="
                << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                << std::endl;
        }
        const double l2_order = std::log2(errors[1][0] / errors[2][0]),
                     h1_order = std::log2(errors[1][1] / errors[2][1]);
        std::cout << "k2 heat finest orders L2=" << l2_order << " H1=" << h1_order << '\n';
        const double nodal_order = std::log2(errors[1][2] / errors[2][2]);
        std::cout << "nodal_L2_order=" << nodal_order;
        if (errors[1][3] > 0 && errors[2][3] > 0)
            std::cout << " fixed_point_QoI_order=" << std::log2(errors[1][3] / errors[2][3]);
        else
            std::cout << " fixed_point_QoI_order=undefined_zero_error";
        std::cout << '\n';
        test::require(nodal_order >= 2.7, "quadratic cut MMS nodal L2 order < 2.7");
        test::require(l2_order >= 2.7, "quadratic cut MMS L2 order < 2.7");
        test::require(h1_order >= 1.8, "quadratic cut MMS H1 order < 1.8");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
