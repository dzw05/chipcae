#include "chipcae/adapt/cutcell/vem2.hpp"
#include "common.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <limits>
using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
int main(int argc, char** argv) {
    try {
        test::require(argc == 3, "strip_end nx consistent_end(0|1)");
        const auto nx = static_cast<unsigned>(std::stoul(argv[1]));
        const bool consistent = std::stoul(argv[2]) != 0;
        test::require(nx >= 16 && nx <= 64 && nx % 16 == 0, "strip end study size");
        constexpr double length = .02, width = .001, t = .0005;
        constexpr double e1 = 20e9, e2 = 130e9, a1 = 17e-6, a2 = 2.6e-6;
        const double A = (e1 + e2) * t, B = (e2 - e1) * t * t / 2, D = (e1 + e2) * t * t * t / 3;
        const double N = (e1 * a1 + e2 * a2) * t, M = (e2 * a2 - e1 * a1) * t * t / 2;
        const double kappa = (A * M - B * N) / (A * D - B * B),
                     extension = (D * N - B * M) / (A * D - B * B);
        Geometry g;
        g.domain = {{0, 0, -t}, {length, width, t}};
        g.regions = {{1, {{{0, 0, 1}, 0}}}, {2, {}}};
        std::array<std::vector<double>, 3> seed;
        for (unsigned i = 0; i <= nx; ++i)
            seed[0].push_back(length * i / nx);
        seed[1] = {0, width};
        seed[2] = {-t, 0, t};
        const auto bg = Background::create(g.domain, seed, 10000, {0});
        test::require(bool(bg), bg.error.c_str());
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        k2::Problem p;
        p.verification_direct = true;
        p.materials = {{1, {1, e1, 0, a1}}, {2, {1, e2, 0, a2}}};
        p.delta_temperature.assign(mesh.value->cells.size(), 1);
        p.temperature_gradient.resize(mesh.value->cells.size());
        p.dirichlet = [](const Vec3& x, std::size_t d) -> std::optional<double> {
            if (d == 1 || (d == 0 && std::abs(x[0]) < 1e-14) ||
                (d == 2 && std::abs(x[0]) < 1e-14 && std::abs(x[2] + t) < 1e-14))
                return 0.;
            return std::nullopt;
        };
        if (consistent)
            p.neumann = [=](const Vec3& x, const Vec3& n, int material) {
                const double young = material == 1 ? e1 : e2, alpha = material == 1 ? a1 : a2;
                // Exact stress of the analytic P2 Timoshenko field, nu=0.
                // Self-equilibrated end stress has zero force and moment,
                // but is pointwise different from a traction-free end.
                return Vec3{
                    young * (extension + kappa * x[2] - alpha) * n[0], -young * alpha * n[1], 0};
            };
        const auto start = std::chrono::steady_clock::now();
        const auto solved = k2::solve_mechanics(*mesh.value, p);
        test::require(bool(solved), solved.error.c_str());
        const auto& s = *solved.value;
        const auto exact = [=](const Vec3& x, std::size_t d) {
            if (d == 0)
                return x[0] * (extension + kappa * x[2]);
            if (d == 1)
                return 0.;
            const double alpha = x[2] < 0 ? a1 : a2;
            return -.5 * kappa * x[0] * x[0] + alpha * x[2] + a1 * t;
        };
        std::vector<double> expected(s.values.size());
        double error = 0, scale = 0, reference_moment_error = 0;
        std::vector<double> analytic_expected(s.values.size());
        for (std::size_t i = 0; i < s.dofs.size(); ++i)
            for (std::size_t d = 0; d < 3; ++d) {
                const auto& dof = s.dofs[i];
                const auto fun = [&](const Vec3& x) { return exact(x, d); };
                double value = fun(dof.point);
                if (dof.kind == k2::DofKind::FaceMean)
                    value = k2::integrate_face(*mesh.value, mesh.value->faces[dof.entity], fun) /
                            mesh.value->faces[dof.entity].area;
                if (dof.kind == k2::DofKind::CellMean)
                    value = k2::integrate_cell(*mesh.value, dof.entity, fun) /
                            mesh.value->cells[dof.entity].volume;
                Vec3 lo = dof.point, hi = dof.point;
                if (dof.kind == k2::DofKind::FaceMean || dof.kind == k2::DofKind::CellMean) {
                    const auto& vertices = dof.kind == k2::DofKind::FaceMean
                                               ? mesh.value->faces[dof.entity].vertices
                                               : mesh.value->cells[dof.entity].vertices;
                    lo = hi = mesh.value->vertices[vertices.front()];
                    for (auto v : vertices)
                        for (std::size_t j = 0; j < 3; ++j) {
                            lo[j] = std::min(lo[j], mesh.value->vertices[v][j]);
                            hi[j] = std::max(hi[j], mesh.value->vertices[v][j]);
                        }
                }
                const auto mean = (lo + hi) * .5;
                const double mean_x2 = (lo[0] * lo[0] + lo[0] * hi[0] + hi[0] * hi[0]) / 3;
                const double alpha = mean[2] < 0 ? a1 : a2;
                const double analytic = d == 0   ? mean[0] * (extension + kappa * mean[2])
                                        : d == 1 ? 0.
                                                 : -.5 * kappa * mean_x2 + alpha * mean[2] + a1 * t;
                analytic_expected[3 * i + d] = analytic;
                reference_moment_error =
                    std::max(reference_moment_error, std::abs(value - analytic));
                expected[3 * i + d] = value;
                error = std::max(error, std::abs(value - s.values[3 * i + d]));
                scale = std::max(scale, std::abs(value));
            }
        long double residual2 = 0, rhs2 = 0, matrix2 = 0, analytic_residual2 = 0, solution2 = 0;
        const auto& sys = *s.system;
        for (std::size_t i = 0; i < sys.matrix.size(); ++i) {
            long double r = sys.rhs[i], analytic_r = r;
            solution2 += static_cast<long double>(expected[sys.free_indices[i]]) *
                         expected[sys.free_indices[i]];
            for (auto k = sys.matrix.offsets[i]; k < sys.matrix.offsets[i + 1]; ++k) {
                r -= static_cast<long double>(sys.matrix.values[k]) *
                     expected[sys.free_indices[sys.matrix.columns[k]]];
                analytic_r -= static_cast<long double>(sys.matrix.values[k]) *
                              analytic_expected[sys.free_indices[sys.matrix.columns[k]]];
                matrix2 += static_cast<long double>(sys.matrix.values[k]) * sys.matrix.values[k];
            }
            analytic_residual2 += analytic_r * analytic_r;
            residual2 += r * r;
            rhs2 += static_cast<long double>(sys.rhs[i]) * sys.rhs[i];
        }
        const auto at = [&](double x) {
            for (std::size_t i = 0; i < s.dofs.size(); ++i)
                if (s.dofs[i].kind == k2::DofKind::Vertex &&
                    norm(s.dofs[i].point - Vec3{x, 0, t}) < 1e-14)
                    return s.values[3 * i + 2];
            throw std::runtime_error("strip end sample missing");
        };
        constexpr double mid = length / 2, dx = length / 8;
        const double curvature = -(at(mid - dx) - 2 * at(mid) + at(mid + dx)) / (dx * dx);
        const auto rss = process_peak_rss_mib();
        test::require(bool(rss), rss.error.c_str());
        std::cout << std::setprecision(15) << "strip_end consistent=" << consistent << " nx=" << nx
                  << " DOF=" << s.free_dofs << " curvature_ratio=" << curvature / kappa
                  << " max_DOF_error_m=" << error << " max_relative_DOF_error=" << error / scale
                  << " analytic_field_CSR_residual=" << std::sqrt(residual2 / rhs2)
                  << " roundoff_scale="
                  << std::numeric_limits<double>::epsilon() * std::sqrt(matrix2 * solution2 / rhs2)
                  << " CSR_residual_over_roundoff="
                  << std::sqrt(residual2) /
                         (std::numeric_limits<double>::epsilon() * std::sqrt(matrix2 * solution2))
                  << " analytic_moment_CSR_residual=" << std::sqrt(analytic_residual2 / rhs2)
                  << " reference_moment_max_error=" << reference_moment_error
                  << " solver_true_residual=" << s.relative_residual
                  << " refinements=" << s.iterations << " peakMiB=" << *rss.value << " seconds="
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                  << std::endl;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
