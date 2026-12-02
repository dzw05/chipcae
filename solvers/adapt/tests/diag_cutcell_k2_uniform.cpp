#include "../src/cutcell_fine_operator.hpp"
#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <limits>
#include <numeric>
#include <sstream>
using namespace package_study;
namespace {
Result<Solution> selected_mechanics(const Mesh& mesh,
                                    const MechanicsProblem& p,
                                    std::span<const double> initial = {}) {
    const char* value = std::getenv("CHIPCAE_CUTCELL_FINE_OPERATOR");
    if (!value)
        return k2::mechanics_state(mesh, p, initial);
    std::string mode(value);
    for (auto& c : mode)
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    if (mode != "ASSEMBLED" && mode != "CELLPACKED" && mode != "RECOMPUTED")
        return {std::nullopt, "unknown diagnostic fine operator"};
    return k2::detail::mechanics_state_with(mesh,
                                            p,
                                            mode == "ASSEMBLED"
                                                ? k2::detail::FineOperator::Assembled
                                                : k2::detail::FineOperator::CellPacked,
                                            initial,
                                            mode == "RECOMPUTED");
}
// Nested uniform re-cut partitions: integrate EACH fine retained convex piece
// into its unique coarse owner. Agglomerates may straddle coarse boundaries,
// so never assign an entire fine agglomerate by its centroid.
void project_finest_heat(const Mesh& coarse,
                         const Mesh& fine,
                         const Solution& heat,
                         MechanicsProblem& mechanics) {
    std::vector<std::size_t> coarse_owner(coarse.pieces.size()), fine_owner(fine.pieces.size());
    std::map<std::uint64_t, std::vector<std::size_t>> by_leaf;
    for (std::size_t e = 0; e < coarse.cells.size(); ++e)
        for (auto p : coarse.cells[e].pieces) {
            coarse_owner[p] = e;
            by_leaf[coarse.pieces[p].leaf].push_back(p);
        }
    for (std::size_t e = 0; e < fine.cells.size(); ++e)
        for (auto p : fine.cells[e].pieces)
            fine_owner[p] = e;
    const auto length = coarse.domain.upper - coarse.domain.lower;
    const double tolerance = 1e-11 * norm(length);
    std::vector<std::array<double, 4>> moments(coarse.cells.size());
    std::vector<double> volume_sum(coarse.cells.size());
    Mesh integration;
    integration.vertices = fine.vertices;
    integration.pieces = fine.pieces;
    integration.cells.resize(1);
    double fine_integral = 0;
    for (std::size_t p = 0; p < fine.pieces.size(); ++p) {
        const auto& piece = fine.pieces[p];
        const auto leaves = coarse.background.locate(piece.centroid, tolerance);
        test::require(bool(leaves), leaves.error.c_str());
        std::optional<std::size_t> owner;
        for (auto leaf : *leaves.value)
            for (auto cp : by_leaf.at(leaf)) {
                if (coarse.pieces[cp].material != piece.material)
                    continue;
                bool inside = true;
                for (const auto& polygon : coarse.pieces[cp].polygons) {
                    const auto a = coarse.vertices[polygon.front()];
                    Vec3 normal{};
                    for (std::size_t j = 1; j + 1 < polygon.size(); ++j)
                        normal = normal + cross(coarse.vertices[polygon[j]] - a,
                                                coarse.vertices[polygon[j + 1]] - a);
                    if (dot(normal, piece.centroid - a) > 1e-14 * norm(length) * norm(normal))
                        inside = false;
                }
                if (inside) {
                    test::require(!owner || *owner == coarse_owner[cp],
                                  "fine piece has multiple coarse owners");
                    owner = coarse_owner[cp];
                }
            }
        test::require(bool(owner), "fine retained piece has no coarse owner");
        const auto e = *owner, fe = fine_owner[p];
        volume_sum[e] += piece.volume;
        integration.cells[0].pieces = {p};
        const auto temperature = [&](const Vec3& x) {
            return heat.field.value(fe, heat.projection[fe], x) - 293.15;
        };
        fine_integral += piece.volume * temperature(piece.centroid);
        moments[e][0] += k2::integrate_cell(integration, 0, temperature);
        for (std::size_t j = 0; j < 3; ++j)
            moments[e][j + 1] += k2::integrate_cell(integration, 0, [&](const Vec3& x) {
                return temperature(x) * (x[j] - coarse.cells[e].centroid[j]) / length[j];
            });
    }
    mechanics.delta_temperature.resize(coarse.cells.size());
    mechanics.temperature_gradient.resize(coarse.cells.size());
    double projected_integral = 0, volume_defect = 0;
    for (std::size_t e = 0; e < coarse.cells.size(); ++e) {
        const auto& c = coarse.cells[e];
        volume_defect = std::max(volume_defect, std::abs(volume_sum[e] / c.volume - 1));
        test::require(std::abs(volume_sum[e] / c.volume - 1) < 1e-10,
                      "nested retained-piece volume mismatch");
        mechanics.delta_temperature[e] = moments[e][0] / c.volume;
        projected_integral += moments[e][0];
        std::array<Vec3, 3> matrix{};
        Vec3 rhs{moments[e][1], moments[e][2], moments[e][3]};
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = 0; j < 3; ++j)
                matrix[i][j] = k2::integrate_cell(coarse, e, [&](const Vec3& x) {
                    return (x[i] - c.centroid[i]) * (x[j] - c.centroid[j]) /
                           (length[i] * length[j]);
                });
        for (std::size_t k = 0; k < 3; ++k) {
            std::size_t pivot = k;
            for (std::size_t i = k + 1; i < 3; ++i)
                if (std::abs(matrix[i][k]) > std::abs(matrix[pivot][k]))
                    pivot = i;
            test::require(std::abs(matrix[pivot][k]) > 1e-28, "singular temperature L2 projection");
            std::swap(matrix[k], matrix[pivot]);
            std::swap(rhs[k], rhs[pivot]);
            for (std::size_t i = k + 1; i < 3; ++i) {
                const double ratio = matrix[i][k] / matrix[k][k];
                for (std::size_t j = k; j < 3; ++j)
                    matrix[i][j] -= ratio * matrix[k][j];
                rhs[i] -= ratio * rhs[k];
            }
        }
        Vec3 gradient{};
        for (std::size_t i = 3; i-- > 0;) {
            double value = rhs[i];
            for (std::size_t j = i + 1; j < 3; ++j)
                value -= matrix[i][j] * gradient[j];
            gradient[i] = value / matrix[i][i];
        }
        for (std::size_t j = 0; j < 3; ++j)
            mechanics.temperature_gradient[e][j] = gradient[j] / length[j];
    }
    const double conservation = std::abs(projected_integral / fine_integral - 1);
    test::require(conservation < 1e-10, "finest heat projection integral conservation");
    std::cout << "finest_heat_L2_projection fine_cells=" << fine.cells.size()
              << " coarse_cells=" << coarse.cells.size()
              << " relative_integral_defect=" << conservation
              << " relative_volume_defect=" << volume_defect << std::endl;
}
} // namespace

int main(int argc, char** argv) {
    try {
        test::require(argc == 3 || argc == 4,
                      "usage: k2_uniform level compare_warm(0|1) "
                      "[heat|constant|centroid|fineheat|linear|linear-centroid]");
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
            const auto mechanics = selected_mechanics(previous_mesh, f.mechanics);
            test::require(bool(mechanics), mechanics.error.c_str());
            previous_mechanics = *mechanics.value;
        }
        const auto replay = std::getenv("CHIPCAE_CUTCELL_REPLAY_MARKS");
        test::require(!std::getenv("CHIPCAE_CUTCELL_REQUIRE_REPLAY") || replay,
                      "adaptive replay requires CHIPCAE_CUTCELL_REPLAY_MARKS");
        const unsigned refinements = compare_warm && level ? 1 : level;
        if (replay) {
            test::require(!compare_warm, "replay uses cold solves");
            std::ifstream history(replay);
            test::require(bool(history), "cannot open adaptive marking history");
            unsigned applied = 0;
            std::string line;
            while (applied < level && std::getline(history, line)) {
                const std::string prefix = "adaptive_marks L=" + std::to_string(applied) + " ids=";
                const auto at = line.find(prefix);
                if (at == std::string::npos)
                    continue;
                std::istringstream ids(line.substr(at + prefix.size()));
                std::vector<Request> marks;
                std::uint64_t id{};
                while (ids >> id)
                    marks.push_back({id, Split::Octree});
                test::require(!marks.empty(), "empty adaptive replay refinement");
                const auto refined = f.background.refine(marks);
                test::require(bool(refined), refined.error.c_str());
                ++applied;
            }
            test::require(applied == level, "incomplete adaptive marking history");
        } else {
            for (unsigned l = 0; l < refinements; ++l) {
                const auto refined = f.background.uniformly_refined();
                test::require(bool(refined), refined.error.c_str());
                f.background = *refined.value;
            }
        }
        const auto start = std::chrono::steady_clock::now();
        const auto mesh = build_mesh(f.background, f.geometry);
        test::require(bool(mesh), mesh.error.c_str());
        const auto dofs = k2::layout(*mesh.value);
        std::cout << std::setprecision(10) << "uniform_k2_size L=" << level
                  << " cells=" << mesh.value->cells.size() << " full_DOF=" << 3 * dofs.size()
                  << std::endl;
        if (size_only)
            return 0;
        const std::string mode = argc == 4 ? argv[3] : "heat";
        const bool prescribed = mode == "constant" || mode == "linear" || mode == "linear-centroid";
        auto heat = prescribed ? Result<Solution>{Solution{}, {}} : solve_heat(*mesh.value, f.heat);
        if (mode == "constant") {
            heat.value->field.nodal.assign(mesh.value->vertices.size(), 293.15);
            f.mechanics.delta_temperature.assign(mesh.value->cells.size(), -100);
        }
        test::require(bool(heat), heat.error.c_str());
        if (mode == "linear" || mode == "linear-centroid") {
            std::vector<double> nodal;
            for (const auto& x : mesh.value->vertices)
                nodal.push_back(293.15 - 100 + 20 * x[2] / .0012 + 10 * x[0] / .01 +
                                6 * x[1] / .01);
            const auto pi = projections(*mesh.value);
            test::require(bool(pi), pi.error.c_str());
            heat.value->projection = *pi.value;
            heat.value->field = project_field(*mesh.value, *pi.value, nodal, 1);
        }
        if (mode == "fineheat") {
            Fixture fine;
            for (unsigned l = 0; l < 2; ++l) {
                const auto refined = fine.background.uniformly_refined();
                test::require(bool(refined), refined.error.c_str());
                fine.background = *refined.value;
            }
            const auto fine_mesh = build_mesh(fine.background, fine.geometry);
            test::require(bool(fine_mesh), fine_mesh.error.c_str());
            const auto fine_heat = solve_heat(*fine_mesh.value, fine.heat);
            test::require(bool(fine_heat), fine_heat.error.c_str());
            const auto values = transfer(*fine_mesh.value, *fine_heat.value, *mesh.value);
            test::require(bool(values), values.error.c_str());
            const auto pi = projections(*mesh.value);
            test::require(bool(pi), pi.error.c_str());
            heat.value->projection = *pi.value;
            heat.value->field = project_field(*mesh.value, *pi.value, *values.value, 1);
            project_finest_heat(*mesh.value, *fine_mesh.value, *fine_heat.value, f.mechanics);
        }
        if (mode != "constant" && mode != "fineheat") {
            test::require(bool(set_temperature(*mesh.value, *heat.value, 293.15, f.mechanics)),
                          "set affine package heat load");
            if (mode == "centroid" || mode == "linear-centroid")
                f.mechanics.temperature_gradient.clear();
        }
        std::map<int, std::array<double, 4>> thermal_moments;
        for (std::size_t e = 0; e < mesh.value->cells.size(); ++e) {
            const auto& c = mesh.value->cells[e];
            const auto& mat = f.mechanics.materials.at(c.material);
            const double ca = mat.young * mat.expansion / (1 - 2 * mat.poisson);
            auto& values = thermal_moments[c.material];
            values[0] += c.volume;
            values[1] += c.volume * f.mechanics.delta_temperature[e];
            values[2] += ca * c.volume * f.mechanics.delta_temperature[e] * (c.centroid[2] - .0006);
            values[3] +=
                ca * k2::integrate_cell(*mesh.value, e, [&](const Vec3& x) {
                    return temperature_value(*mesh.value, f.mechanics, e, x) * (x[2] - .0006);
                });
        }
        for (const auto& [material, m] : thermal_moments)
            std::cout << "thermal_moments mode=" << mode << " L=" << level
                      << " material=" << material << " volume=" << m[0]
                      << " mean_DT=" << m[1] / m[0] << " centroid_bending_work=" << 2 * m[2]
                      << " actual_bending_work=" << 2 * m[3]
                      << " lost_gradient_work=" << 2 * (m[3] - m[2]) << std::endl;
        const char* fine_env = std::getenv("CHIPCAE_CUTCELL_FINE_OPERATOR");
        const std::string fine_mode = fine_env ? fine_env : "DEFAULT";
        const auto state = selected_mechanics(*mesh.value, f.mechanics);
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
        long double energy = 0;
        for (std::size_t i = 0; i < s.system->matrix.size(); ++i)
            for (auto k = s.system->matrix.offsets[i]; k < s.system->matrix.offsets[i + 1]; ++k)
                energy += s.extended_values[s.system->free_indices[i]] *
                          s.system->matrix.values[k] *
                          s.extended_values[s.system->free_indices[s.system->matrix.columns[k]]];
        if (k2::detail::packed_data(*s.system)) {
            std::vector<double> reduced;
            for (auto i : s.system->free_indices)
                reduced.push_back(s.values[i]);
            const auto action = k2::detail::apply_cell_packed(*s.system, reduced);
            test::require(bool(action), action.error.c_str());
            for (std::size_t i = 0; i < reduced.size(); ++i)
                energy += static_cast<long double>(reduced[i]) * action.value->at(i);
        }
        const double stabilization = std::accumulate(
            state.value->stabilization.begin(), state.value->stabilization.end(), 0.);
        std::cout << "vem_energy mode=" << mode << " L=" << level << " uKu=" << double(energy)
                  << " stabilization=" << stabilization
                  << " stabilization_fraction=" << stabilization / double(energy) << std::endl;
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
        double trace_hi = -std::numeric_limits<double>::infinity(), trace_lo = -trace_hi;
        for (std::size_t fi = 0; fi < mesh.value->faces.size(); ++fi) {
            const auto& face = mesh.value->faces[fi];
            if (face.owners.size() != 1 || std::abs(face.centroid[2] - .0012) > 1e-14)
                continue;
            for (std::size_t j = 1; j + 1 < face.vertices.size(); ++j)
                for (unsigned a = 0; a <= 20; ++a)
                    for (unsigned b = 0; b + a <= 20; ++b) {
                        const auto x =
                            mesh.value->vertices[face.vertices[0]] * (1 - double(a + b) / 20) +
                            mesh.value->vertices[face.vertices[j]] * (double(a) / 20) +
                            mesh.value->vertices[face.vertices[j + 1]] * (double(b) / 20);
                        const Vec3 basis{1, (x[0] + .005) / .01, (x[1] + .005) / .01};
                        const double residual =
                            k2::face_value(s.system->faces[fi], s.values, x, 3, 2) -
                            dot(q.value->top_plane, basis);
                        trace_hi = std::max(trace_hi, residual);
                        trace_lo = std::min(trace_lo, residual);
                    }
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
        const auto csr_bytes = [](const CsrMatrix& a) {
            return (a.offsets.capacity() + a.columns.capacity()) * sizeof(std::size_t) +
                   a.values.capacity() * sizeof(double);
        };
        const std::size_t heat_bytes =
            csr_bytes(heat.value->matrix) +
            sizeof(double) * (heat.value->rhs.capacity() + heat.value->field.nodal.capacity());
        std::cout << "thermal_storage bytes=" << heat_bytes
                  << " heat_setup_s=" << heat.value->solver_stats.setup_seconds
                  << " heat_solve_s=" << heat.value->solver_stats.solve_seconds << '\n';
        std::cout << "uniform_k2 fine_operator=" << fine_mode
                  << " path=" << (replay ? "adaptive-replay" : "uniform") << " mode=" << mode
                  << " L=" << level << " cells=" << mesh.value->cells.size()
                  << " mech_DOF=" << state.value->free_dofs.size() << " QT=" << q.value->value[0]
                  << " Qwarp=" << q.value->value[1] << " Qtrac=" << q.value->value[2]
                  << " PV_sampled_Pi2=" << trace_hi - trace_lo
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
            const auto warm_state = selected_mechanics(*mesh.value, f.mechanics, *warm.value);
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
