#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
using namespace package_study;
int main(int argc, char** argv) {
    try {
        test::require(argc == 3 || argc == 4,
                      "usage: k2_uniform level compare_warm(0|1) [heat|constant|centroid]");
        const auto level = static_cast<unsigned>(std::stoul(argv[1]));
        const bool size_only = std::string(argv[2]) == "size";
        const bool compare_warm = !size_only && std::stoul(argv[2]) != 0;
        Fixture f;
        Mesh previous_mesh;
        Solution previous_heat, previous_mechanics;
        if (compare_warm && level) {
            for (unsigned l = 1; l < level; ++l) {
                const auto refined = f.background.uniformly_refined();
                test::require(bool(refined), refined.error.c_str());
                f.background = *refined.value;
            }
            const auto coarse = build_mesh(f.background, f.geometry);
            test::require(bool(coarse), coarse.error.c_str());
            previous_mesh = *coarse.value;
            const auto heat = solve_heat(previous_mesh, f.heat);
            test::require(bool(heat), heat.error.c_str());
            previous_heat = *heat.value;
            test::require(bool(set_temperature(previous_mesh, previous_heat, 293.15, f.mechanics)),
                          "set affine coarse heat load");
            const auto mechanics = k2::mechanics_state(previous_mesh, f.mechanics);
            test::require(bool(mechanics), mechanics.error.c_str());
            previous_mechanics = *mechanics.value;
        }
        const unsigned refinements = compare_warm && level ? 1 : level;
        for (unsigned l = 0; l < refinements; ++l) {
            const auto refined = f.background.uniformly_refined();
            test::require(bool(refined), refined.error.c_str());
            f.background = *refined.value;
        }
        const auto start = std::chrono::steady_clock::now();
        const auto mesh = build_mesh(f.background, f.geometry);
        test::require(bool(mesh), mesh.error.c_str());
        const auto dofs = k2::layout(*mesh.value);
        std::cout << std::setprecision(12) << "uniform_k2_size L=" << level
                  << " cells=" << mesh.value->cells.size() << " full_DOF=" << 3 * dofs.size()
                  << std::endl;
        if (size_only)
            return 0;
        const std::string mode = argc == 4 ? argv[3] : "heat";
        auto heat =
            mode == "constant" ? Result<Solution>{Solution{}, {}} : solve_heat(*mesh.value, f.heat);
        if (mode == "constant") {
            heat.value->field.nodal.assign(mesh.value->vertices.size(), 293.15);
            f.mechanics.delta_temperature.assign(mesh.value->cells.size(), -100);
        }
        test::require(bool(heat), heat.error.c_str());
        if (mode != "constant") {
            test::require(bool(set_temperature(*mesh.value, *heat.value, 293.15, f.mechanics)),
                          "set affine package heat load");
            if (mode == "centroid")
                f.mechanics.temperature_gradient.clear();
        }
        const auto state = k2::mechanics_state(*mesh.value, f.mechanics);
        test::require(bool(state), state.error.c_str());
        const auto q = quantities(*mesh.value,
                                  f.heat,
                                  f.mechanics,
                                  *heat.value,
                                  *state.value,
                                  293.15,
                                  &*f.options.traction_restriction);
        test::require(bool(q), q.error.c_str());
        Vec3 orthogonality{};
        double area = 0;
        const auto& s = *state.value->field.quadratic;
        for (std::size_t i = 0; i < mesh.value->faces.size(); ++i) {
            const auto& face = mesh.value->faces[i];
            if (face.owners.size() != 1 ||
                std::abs(face.centroid[2] - mesh.value->domain.upper[2]) > 1e-14)
                continue;
            area += face.area;
            for (std::size_t d = 0; d < 3; ++d)
                orthogonality[d] += k2::integrate_face(*mesh.value, face, [&](const Vec3& x) {
                    const Vec3 basis{1, (x[0] + .005) / .01, (x[1] + .005) / .01};
                    const auto value = k2::face_value(s.system->faces[i], s.values, x, 3, 2);
                    return (value - dot(q.value->top_plane, basis)) * basis[d];
                });
        }
        double constraint_defect = 0;
        for (std::size_t i = 0; i < s.dofs.size(); ++i)
            for (std::size_t d = 0; d < 3; ++d) {
                const auto fixed = f.mechanics.dirichlet(0, s.dofs[i].point, d);
                if (fixed)
                    constraint_defect =
                        std::max(constraint_defect, std::abs(s.values[3 * i + d] - *fixed));
            }
        const auto rss = process_peak_rss_mib();
        test::require(bool(rss), rss.error.c_str());
        std::cout << "uniform_k2 mode=" << mode << " L=" << level
                  << " cells=" << mesh.value->cells.size()
                  << " mech_DOF=" << state.value->free_dofs.size() << " QT=" << q.value->value[0]
                  << " Qwarp=" << q.value->value[1] << " Qtrac=" << q.value->value[2]
                  << " solver=" << s.solver_stats.solver << " iterations=" << s.iterations
                  << " true_residual=" << s.relative_residual
                  << " plane_defect_m=" << norm(orthogonality) / area
                  << " constraint_defect_m=" << constraint_defect << " peakMiB=" << *rss.value
                  << " RSS_bytes_per_DOF=" << double(*rss.value) * 1048576 / double(s.free_dofs)
                  << " seconds="
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                  << std::endl;
        if (compare_warm && level) {
            const auto warm = transfer(previous_mesh, previous_mechanics, *mesh.value);
            test::require(bool(warm), warm.error.c_str());
            // Same converged thermal load: isolate the mechanics transfer.
            const auto warm_state = k2::mechanics_state(*mesh.value, f.mechanics, *warm.value);
            test::require(bool(warm_state), warm_state.error.c_str());
            const auto warm_q = quantities(*mesh.value,
                                           f.heat,
                                           f.mechanics,
                                           *heat.value,
                                           *warm_state.value,
                                           293.15,
                                           &*f.options.traction_restriction);
            test::require(bool(warm_q), warm_q.error.c_str());
            double error = 0;
            const auto& u = warm_state.value->field.quadratic->values;
            for (std::size_t i = 0; i < u.size(); ++i)
                error = std::max(error, std::abs(s.values[i] - u[i]));
            std::cout << "uniform_k2_warm L=" << level << " max_DOF_difference_m=" << error
                      << " Qwarp=" << warm_q.value->value[1] << " relative_Qwarp_difference="
                      << std::abs(q.value->value[1] - warm_q.value->value[1]) / q.value->value[1]
                      << " iterations=" << warm_state.value->iterations
                      << " true_residual=" << warm_state.value->relative_residual << std::endl;
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
