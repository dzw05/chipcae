#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "chipcae/adapt/cutcell/quadrature.hpp"
#include "cutcell_fine_operator.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <set>

using namespace package_study;
namespace {
void stabilization_probe(const Mesh& mesh, const HeatProblem& problem, const Solution& primal) {
    std::vector<double> trial(primal.free_dofs.size()), load(mesh.vertices.size());
    for (std::size_t i = 0; i < trial.size(); ++i) {
        const auto& x = mesh.vertices[primal.free_dofs[i]];
        trial[i] = (x[2] / .0012) * (1 + std::pow(x[0] / .01, 3) + .4 * std::pow(x[1] / .01, 3) +
                                     std::pow(x[2] / .0012, 3));
    }
    const auto product = primal.matrix.multiply(trial);
    for (std::size_t i = 0; i < trial.size(); ++i)
        load[primal.free_dofs[i]] = product[i];
    const auto dual = solve_adjoint(mesh, primal, load);
    test::require(bool(dual), dual.error.c_str());
    const auto recovered = enrich(mesh, *dual.value);
    test::require(bool(recovered), recovered.error.c_str());
    const auto actual = heat_goal_estimate(mesh, problem, primal, load);
    test::require(bool(actual), actual.error.c_str());
    double largest_error = 0, scale = 0, stabilization_sum = 0, reproduction_error = 0;
    for (std::size_t i = 0; i < trial.size(); ++i)
        reproduction_error = std::max(reproduction_error,
                                      std::abs(dual.value->nodal[primal.free_dofs[i]] - trial[i]));
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& cell = mesh.cells[e];
        const auto& projection = primal.projection[e];
        const auto& material = problem.materials.at(cell.material);
        const auto weight = [&](const Vec3& x) {
            return (*recovered.value)[e][0](x) - dual.value->value(e, projection, x);
        };
        double strong = (problem.source ? problem.source(cell.centroid, cell.material) : 0.) *
                        k2::integrate_cell(mesh, e, weight);
        for (const auto ref : cell.faces) {
            const auto& face = mesh.faces[ref.face];
            const auto normal = face.normal * ref.sign;
            const double flux = material.conductivity * dot(primal.field.gradient[0][e], normal);
            double defect = 0;
            if (face.owners.size() == 2) {
                const auto other = face.owners[0] == e ? face.owners[1] : face.owners[0];
                defect =
                    .5 * (flux - problem.materials.at(mesh.cells[other].material).conductivity *
                                     dot(primal.field.gradient[0][other], normal));
            } else {
                bool essential = true;
                for (const auto vertex : face.vertices)
                    essential =
                        essential && bool(problem.dirichlet(vertex, mesh.vertices[vertex], 0));
                if (!essential)
                    defect = flux - (problem.neumann
                                         ? problem.neumann(face.centroid, normal, cell.material)
                                         : 0.);
            }
            const double trace_weight =
                k2::integrate_face(
                    mesh, face, [&](const Vec3& x) { return (*recovered.value)[e][0](x); }) -
                integrate_face_field(mesh, face, *dual.value, 0);
            strong -= defect * trace_weight;
        }
        const auto matrix = detail::heat_stabilization_matrix(mesh, e, projection, material);
        std::vector<double> u(cell.vertices.size()), w(u.size());
        double mean_u = 0, mean_w = 0;
        for (std::size_t i = 0; i < u.size(); ++i) {
            const auto v = cell.vertices[i];
            u[i] = primal.field.nodal[v];
            w[i] = (*recovered.value)[e][0](mesh.vertices[v]) - dual.value->nodal[v];
            mean_u += u[i] / static_cast<double>(u.size());
            mean_w += w[i] / static_cast<double>(w.size());
        }
        // S annihilates affine polynomials. Removing constants reduces only
        // cancellation; S itself is obtained from actual assembly, not trace/n.
        long double stabilization = 0;
        for (std::size_t i = 0; i < u.size(); ++i)
            for (std::size_t j = 0; j < w.size(); ++j)
                stabilization +=
                    static_cast<long double>(u[i] - mean_u) * matrix(i, j) * (w[j] - mean_w);
        const double pairing = static_cast<double>(stabilization);
        stabilization_sum += std::abs(pairing);
        const double expected = std::abs(strong - pairing);
        const double observed = std::sqrt(actual.value->indicators[e]);
        largest_error = std::max(largest_error, std::abs(observed - expected));
        scale = std::max({scale, expected, std::abs(strong), std::abs(pairing)});
    }
    std::cout << "heat_stabilization_probe cells=" << mesh.cells.size()
              << " dual_manufactured_max_error=" << reproduction_error
              << " nonzero_stabilization_abs_sum=" << stabilization_sum
              << " residual_pairing_max_abs_error=" << largest_error
              << " residual_pairing_relative_error=" << (scale > 0 ? largest_error / scale : 0.)
              << " relative_defined=" << (scale > 0) << std::endl;
    test::require(reproduction_error < 1e-10, "manufactured heat dual reproduction");
    test::require(stabilization_sum > 1e-10, "stabilization probe is nontrivial");
    test::require(largest_error <= 1e-10 * scale + 1e-16,
                  "heat DWR correction differs from assembled VEM stabilization pairing");
}
void transfer_probe(const Mesh& coarse, const Solution& heat, Fixture& fixture) {
    std::vector<Request> requests;
    for (const auto& leaf : fixture.background.leaves())
        requests.push_back({leaf.id, Split::Octree});
    test::require(bool(fixture.background.refine(requests)), "transfer probe refinement");
    const auto fine = build_mesh(fixture.background, fixture.geometry);
    test::require(bool(fine), fine.error.c_str());
    const auto fine_heat = solve_heat(*fine.value, fixture.heat);
    test::require(bool(fine_heat), fine_heat.error.c_str());
    auto mechanics = fixture.mechanics;
    const auto audit =
        detail::retained_heat_transfer_audit(coarse, *fine.value, *fine_heat.value, mechanics);
    const double scale = std::abs(audit.consistent_integral);
    const double difference = std::abs(audit.consistent_integral - audit.centroid_integral);
    std::cout << "affine_integral_rule_relative_difference="
              << (scale > 0 ? difference / scale : 0.)
              << " fine_field_is_k1_affine=1 truth_reference=none" << std::endl;
    test::require(difference <= 1e-12 * scale + 1e-25, "affine source integral rules disagree");
    mechanics = fixture.mechanics;
    const auto identity = detail::retained_heat_transfer_audit(coarse, coarse, heat, mechanics);
    test::require(identity.relative_L2 <= 1e-13,
                  "same-grid retained-piece heat transfer is not identity");
    auto zero = heat;
    zero.field.nodal.assign(zero.field.nodal.size(), 293.15);
    for (auto& mean : zero.field.mean)
        mean = {293.15, 0, 0};
    zero.field.gradient[0].assign(coarse.cells.size(), {});
    const auto zero_audit = detail::retained_heat_transfer_audit(coarse, coarse, zero, mechanics);
    test::require(!zero_audit.relative_L2_defined && zero_audit.absolute_L2 < 1e-25,
                  "zero heat transfer must report absolute error without division by zero");
}
void transfer_geometry_audit(const Mesh& heat_geometry,
                             const Mesh& mesh,
                             const Solution& heat,
                             const MechanicsProblem& problem,
                             const Solution& mechanics,
                             std::string_view path,
                             std::size_t level) {
    test::require(heat_geometry.cells.size() == mesh.cells.size(),
                  "heat/mechanics cell ID sets differ");
    test::require(bool(mechanics.field.quadratic), "package mechanics must be quadratic");
    test::require(problem.delta_temperature.size() == mesh.cells.size() &&
                      problem.temperature_gradient.size() == mesh.cells.size(),
                  "mechanical temperature coefficient IDs differ from heat");
    const auto& state = *mechanics.field.quadratic;
    test::require(state.cells.size() == mesh.cells.size() &&
                      state.system->cells.size() == mesh.cells.size(),
                  "mechanics operator cell IDs differ from heat");
    std::vector<std::size_t> vertex_dof(mesh.vertices.size(),
                                        std::numeric_limits<std::size_t>::max());
    for (std::size_t i = 0; i < state.dofs.size(); ++i)
        if (state.dofs[i].kind == k2::DofKind::Vertex)
            vertex_dof.at(state.dofs[i].entity) = i;
    const double size = norm(mesh.domain.upper - mesh.domain.lower);
    double geometry_error = 0, error = 0, norm_t = 0, norm_dt = 0, coefficient_error = 0,
           centroid_temperature_error = 0;
    std::size_t coordinates = 0;
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        const auto& h = heat_geometry.cells[e];
        const auto& m = mesh.cells[e];
        test::require(h.material == m.material && h.leaves == m.leaves && h.pieces == m.pieces &&
                          h.vertices == m.vertices,
                      "heat/mechanics cell keys or topology differ");
        geometry_error = std::max(geometry_error, norm(h.centroid - m.centroid) / size);
        geometry_error = std::max(geometry_error, norm(state.cells[e].origin - m.centroid) / size);
        for (const auto vertex : m.vertices) {
            const auto id = vertex_dof.at(vertex);
            test::require(id < state.dofs.size() &&
                              std::binary_search(state.system->cells[e].ids.begin(),
                                                 state.system->cells[e].ids.end(),
                                                 id),
                          "mechanics cell misses heat vertex ID");
            geometry_error =
                std::max(geometry_error,
                         norm(heat_geometry.vertices[vertex] - mesh.vertices[vertex]) / size);
            geometry_error =
                std::max(geometry_error, norm(state.dofs[id].point - mesh.vertices[vertex]) / size);
            coordinates += 3;
        }
        coefficient_error = std::max(
            coefficient_error, norm(problem.temperature_gradient[e] - heat.field.gradient[0][e]));
        centroid_temperature_error =
            std::max(centroid_temperature_error,
                     std::abs(problem.delta_temperature[e] -
                              (heat.field.value(e, heat.projection[e], m.centroid) - 293.15)));
        error += k2::integrate_cell(mesh, e, [&](const Vec3& x) {
            const double difference = temperature_value(mesh, problem, e, x) + 293.15 -
                                      heat.field.value(e, heat.projection[e], x);
            return difference * difference;
        });
        norm_t += k2::integrate_cell(mesh, e, [&](const Vec3& x) {
            return std::pow(heat.field.value(e, heat.projection[e], x), 2);
        });
        norm_dt += k2::integrate_cell(mesh, e, [&](const Vec3& x) {
            return std::pow(heat.field.value(e, heat.projection[e], x) - 293.15, 2);
        });
    }
    const double relative = norm_t > 0 ? std::sqrt(error / norm_t) : 0.;
    std::cout << std::setprecision(17) << "coupled_transfer_audit path=" << path << " L=" << level
              << " cell_ids_compared=" << mesh.cells.size()
              << " coordinates_compared=" << coordinates
              << " geometry_max_relative=" << geometry_error
              << " temperature_L2_absolute=" << std::sqrt(error)
              << " temperature_L2_relative=" << relative
              << " temperature_relative_defined=" << (norm_t > 0)
              << " delta_temperature_L2_relative="
              << (norm_dt > 0 ? std::sqrt(error / norm_dt) : 0.)
              << " delta_relative_defined=" << (norm_dt > 0)
              << " gradient_coefficient_max_difference=" << coefficient_error
              << " centroid_temperature_max_difference=" << centroid_temperature_error << std::endl;
    test::require(geometry_error <= 1e-14, "heat/mechanics geometries differ");
    test::require(norm_t > 0 ? relative <= 1e-13 : std::sqrt(error) <= 1e-16,
                  "temperature transfer introduces interpolation error");
}
void uniform_sequence() {
    Fixture f;
    StopInput history;
    history.characteristic = f.options.characteristic;
    history.tol_rel = f.options.tolerances;
    history.gci_policy = f.options.gci_policy;
    for (unsigned level = 0; level <= 2; ++level) {
        const auto started = std::chrono::steady_clock::now();
        const auto built = build_mesh(f.background, f.geometry);
        test::require(bool(built), built.error.c_str());
        const auto& mesh = *built.value;
        const auto heat_geometry = mesh;
        const auto heat = solve_heat(mesh, f.heat);
        test::require(bool(heat), heat.error.c_str());
        test::require(bool(set_temperature(mesh, *heat.value, 293.15, f.mechanics)),
                      "set_temperature");
        const auto mechanics = k2::mechanics_state(mesh, f.mechanics);
        test::require(bool(mechanics), mechanics.error.c_str());
        transfer_geometry_audit(
            heat_geometry, mesh, *heat.value, f.mechanics, *mechanics.value, "UNIFORM", level);
        const auto q = quantities(mesh,
                                  f.heat,
                                  f.mechanics,
                                  *heat.value,
                                  *mechanics.value,
                                  293.15,
                                  &*f.options.traction_restriction);
        test::require(bool(q), q.error.c_str());
        LevelRecord record;
        record.qoi = q.value->value;
        record.counts = {mesh.cells.size(),
                         mechanics.value->free_dofs.size(),
                         mechanics.value->free_dofs.size()};
        history.history.push_back(record);
        const auto scales = qoi_scales(record.qoi, f.options.characteristic);
        test::require(bool(scales), scales.error.c_str());
        std::cout << std::setprecision(17) << "coupled_compare path=UNIFORM L=" << level
                  << " cells=" << mesh.cells.size() << " DOF=" << record.counts[1]
                  << " QT=" << record.qoi[0] << " Qwarp=" << record.qoi[1]
                  << " Qtrac=" << record.qoi[2];
        for (std::size_t goal = 0; goal < kQoiCount; ++goal) {
            auto one = history;
            std::vector<double> values;
            std::vector<std::size_t> counts;
            for (auto& row : one.history) {
                values.push_back(row.qoi[goal]);
                counts.push_back(row.counts[goal]);
                row.qoi.fill(row.qoi[goal]);
                row.counts.fill(row.counts[goal]);
            }
            one.tol_rel.fill(f.options.tolerances[goal]);
            one.gci_policy.fill(f.options.gci_policy[goal]);
            const auto stop = check_stop(one);
            const auto cross =
                gci(values, counts, (*scales.value)[goal], f.options.gci_policy[goal]);
            const double delta = level ? values[level] - values[level - 1]
                                       : std::numeric_limits<double>::quiet_NaN();
            const double coarse_delta = level > 1 ? values[level - 1] - values[level - 2] : 0.;
            const double ratio =
                level > 1 ? (std::abs(coarse_delta) > 0 ? delta / coarse_delta
                                                        : std::numeric_limits<double>::infinity())
                          : std::numeric_limits<double>::quiet_NaN();
            const auto category =
                cross       ? (cross.value->oscillatory ? "Stern" : "GCI")
                : level < 2 ? "pending"
                : std::abs(delta) >= std::abs(values[level - 1] - values[level - 2])
                    ? "divergent"
                    : "order_outside_range";
            std::cout << " q=" << goal << " delta=" << delta << " R=" << ratio
                      << " class=" << category << " window_passed=" << stop.doors[0].passed;
        }
        const auto rss = process_peak_rss_mib();
        test::require(bool(rss) && *rss.value < 15360, "uniform coupled RSS guard");
        std::cout
            << " eta=unmeasured global_door=uncertified peakMiB=" << *rss.value
            << " iterations=" << mechanics.value->iterations
            << " residual=" << mechanics.value->relative_residual << " seconds="
            << std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()
            << std::endl;
        if (level < 2) {
            std::vector<Request> requests;
            for (const auto& leaf : f.background.leaves())
                requests.push_back({leaf.id, Split::Octree});
            const auto refined = f.background.refine(requests);
            test::require(bool(refined), refined.error.c_str());
        }
    }
}
void adaptive_sequence() {
    Fixture f;
    f.options.maximum_levels = 7;
    std::size_t audited = 0, observed = 0;
    const auto result = detail::run_loop_with_transfer_audit(
        f.background,
        f.geometry,
        f.heat,
        f.mechanics,
        f.options,
        [&](const Mesh& heat_mesh,
            const Mesh& mesh,
            const Solution& heat,
            const MechanicsProblem& problem,
            const Solution& mechanics) {
            transfer_geometry_audit(
                heat_mesh, mesh, heat, problem, mechanics, "ADAPTIVE", audited++);
        },
        [&](const LoopLevel& row,
            const Mesh&,
            const Solution&,
            const QoiValues&,
            std::span<const Request> marks) {
            ++observed;
            std::set<std::uint64_t> ids;
            for (const auto& mark : marks)
                test::require(ids.insert(mark.id).second, "coupled marking refines a leaf twice");
            std::cout << std::setprecision(17) << "coupled_compare path=ADAPTIVE L=" << row.level
                      << " cells=" << row.cells << " DOF=" << row.mechanics_free_dofs
                      << " QT=" << row.qoi[0] << " Qwarp=" << row.qoi[1] << " Qtrac=" << row.qoi[2];
            for (std::size_t q = 0; q < kQoiCount; ++q)
                std::cout << " q=" << q << " eta=" << row.eta[q] << " R=" << row.window_ratio[q]
                          << " class=" << row.window_class[q] << " passed=" << row.door_passed[q];
            std::cout << " hotspot=" << row.temperature_hotspot[0] << '/'
                      << row.temperature_hotspot[1] << '/' << row.temperature_hotspot[2]
                      << " hotspot_h=" << row.hotspot_h
                      << " thermal_marks_hotspot=" << row.temperature_marks_hotspot
                      << " peakMiB=" << row.peak_rss_mib << " seconds=" << row.wall_seconds
                      << std::endl;
            std::cout << "coupled_compare_marks L=" << row.level << " ids=";
            for (const auto& mark : marks)
                std::cout << ' ' << mark.id;
            std::cout << std::endl;
        });
    test::require(audited == observed && observed >= 3, "coupled diagnostic lacks audited L0-L2");
    std::cout << "measured_gate_d=" << (result ? "GREEN" : "RED") << " reason=" << result.error
              << std::endl;
}
void heat_coverage_control(bool cover_hotspot) {
    Fixture f;
    unsigned levels = 7;
    if (const auto* value = std::getenv("CHIPCAE_CUTCELL_COVERAGE_LEVELS")) {
        std::size_t consumed = 0;
        const auto parsed = std::stoul(value, &consumed);
        test::require(consumed == std::string(value).size() && parsed >= 7 && parsed <= 12,
                      "heat coverage diagnostic requires7..12levels");
        levels = static_cast<unsigned>(parsed);
    }
    const auto run_start = std::chrono::steady_clock::now();
    StopInput history;
    history.characteristic = f.options.characteristic;
    history.tol_rel.fill(f.options.tolerances[0]);
    history.gci_policy.fill(f.options.gci_policy[0]);
    for (unsigned level = 0; level < levels; ++level) {
        const auto level_start = std::chrono::steady_clock::now();
        const auto built = build_mesh(f.background, f.geometry);
        test::require(bool(built), built.error.c_str());
        const auto& mesh = *built.value;
        const auto heat = solve_heat(mesh, f.heat);
        test::require(bool(heat), heat.error.c_str());
        const auto estimator = enriched_heat_max(mesh, f.heat, *heat.value);
        test::require(bool(estimator), estimator.error.c_str());
        DwrReport dwr;
        for (auto& goal : dwr.goal)
            goal.indicators.assign(mesh.cells.size(), 0);
        dwr.goal[0] = estimator.value->estimate;
        const auto marked = goal_marking(mesh, dwr, {1, 0, 0});
        test::require(bool(marked), marked.error.c_str());
        auto requests = *marked.value;
        std::set<std::uint64_t> ids;
        for (const auto& request : requests)
            test::require(ids.insert(request.id).second, "duplicate thermal mark");
        std::size_t hottest = mesh.cells.front().vertices.front();
        for (const auto& cell : mesh.cells)
            for (const auto vertex : cell.vertices)
                if (heat.value->field.nodal[vertex] > heat.value->field.nodal[hottest])
                    hottest = vertex;
        const auto leaves = f.background.locate(
            mesh.vertices[hottest], 1e-12 * norm(mesh.domain.upper - mesh.domain.lower));
        test::require(bool(leaves), leaves.error.c_str());
        double size = std::numeric_limits<double>::infinity();
        bool covered = false;
        for (const auto& leaf : f.background.leaves())
            if (std::find(leaves.value->begin(), leaves.value->end(), leaf.id) !=
                leaves.value->end()) {
                size = std::min(size, std::cbrt(volume(leaf.box)));
                covered = covered || ids.contains(leaf.id);
                if (cover_hotspot && ids.insert(leaf.id).second)
                    requests.push_back({leaf.id, Split::Octree});
            }
        const double qt = heat.value->field.nodal[hottest] - 293.15;
        LevelRecord record;
        record.qoi.fill(qt);
        record.counts.fill(mesh.cells.size());
        history.history.push_back(record);
        history.dwr_eta.fill(estimator.value->estimate.eta);
        const auto stop = check_stop(history);
        const auto n = history.history.size();
        const double fine_delta = n > 1 ? qt - history.history[n - 2].qoi[0] : 0.;
        const double coarse_delta =
            n > 2 ? history.history[n - 2].qoi[0] - history.history[n - 3].qoi[0] : 0.;
        const double ratio = n > 2 && std::abs(coarse_delta) > 0
                                 ? fine_delta / coarse_delta
                                 : std::numeric_limits<double>::quiet_NaN();
        std::cout << std::setprecision(17)
                  << "heat_coverage_control mode=" << (cover_hotspot ? "COVER_HOTSPOT" : "CURRENT")
                  << " L=" << level << " cells=" << mesh.cells.size() << " QT=" << qt
                  << " eta=" << estimator.value->estimate.eta << " eta_over_Q="
                  << (std::abs(qt) > 0 ? estimator.value->estimate.eta / std::abs(qt)
                                       : std::numeric_limits<double>::quiet_NaN())
                  << " eta_relative_defined=" << (std::abs(qt) > 0) << " R=" << ratio
                  << " passed=" << stop.doors[0].passed << " hotspot_h=" << size
                  << " DWR_covers_hotspot=" << covered << " original_marks=" << marked.value->size()
                  << " control_marks=" << requests.size() << std::endl;
        const auto rss = process_peak_rss_mib();
        test::require(bool(rss) && *rss.value < 15360, "heat coverage memory guard");
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - level_start).count();
        const double elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - run_start).count();
        if (elapsed + 2 * seconds > 540) {
            test::require(level >= 2, "heat coverage diagnostic lacks three levels");
            std::cout << "heat_coverage_checkpoint level=" << level << " peakMiB=" << *rss.value
                      << std::endl;
            break;
        }
        if (level + 1 < levels) {
            const auto refined = f.background.refine(requests);
            test::require(bool(refined), refined.error.c_str());
        }
    }
}
} // namespace
int main() {
    try {
        std::cout << std::setprecision(17);
        std::string path = std::getenv("CHIPCAE_CUTCELL_COUPLED_PATH")
                               ? std::getenv("CHIPCAE_CUTCELL_COUPLED_PATH")
                               : "PROBES";
        for (auto& c : path)
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        test::require(path == "PROBES" || path == "UNIFORM" || path == "ADAPTIVE" ||
                          path == "HEAT_CONTROL",
                      "unknown coupled diagnostic path");
        if (path == "HEAT_CONTROL") {
            heat_coverage_control(false);
            heat_coverage_control(true);
            return 0;
        }
        if (path == "UNIFORM") {
            uniform_sequence();
            return 0;
        }
        if (path == "ADAPTIVE") {
            adaptive_sequence();
            return 0;
        }
        Fixture fixture;
        const auto mesh = build_mesh(fixture.background, fixture.geometry);
        test::require(bool(mesh), mesh.error.c_str());
        const auto heat = solve_heat(*mesh.value, fixture.heat);
        test::require(bool(heat), heat.error.c_str());
        stabilization_probe(*mesh.value, fixture.heat, *heat.value);
        transfer_probe(*mesh.value, *heat.value, fixture);
        const auto heat_geometry = *mesh.value;
        auto mechanics_problem = fixture.mechanics;
        test::require(bool(set_temperature(*mesh.value, *heat.value, 293.15, mechanics_problem)),
                      "probe thermal coefficients");
        const auto mechanics = k2::mechanics_state(*mesh.value, mechanics_problem);
        test::require(bool(mechanics), mechanics.error.c_str());
        transfer_geometry_audit(heat_geometry,
                                *mesh.value,
                                *heat.value,
                                mechanics_problem,
                                *mechanics.value,
                                "PROBES",
                                0);
        const auto rss = process_peak_rss_mib();
        test::require(bool(rss) && *rss.value < 2048, "coupled consistency test RSS exceeds2GiB");
        std::cout << "coupled_consistency peakMiB=" << *rss.value << std::endl;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
