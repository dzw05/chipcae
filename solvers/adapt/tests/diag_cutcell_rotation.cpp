#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "package_fixture.hpp"

#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>
using namespace package_study;
int main(int argc, char** argv) {
    try {
        test::require(argc == 3 || (argc == 4 && std::string(argv[3]) == "geometry"),
                      "usage: rotation level angle_degrees [geometry]");
        const auto level = static_cast<unsigned>(std::stoul(argv[1]));
        const double angle = std::stod(argv[2]) * std::numbers::pi / 180;
        Fixture f;
        const Vec3 u{std::cos(angle), std::sin(angle), 0}, v{-std::sin(angle), std::cos(angle), 0};
        f.geometry.regions[0].planes[0].normal = u;
        f.geometry.regions[0].planes[1].normal = -u;
        f.geometry.regions[0].planes[2].normal = v;
        f.geometry.regions[0].planes[3].normal = -v;
        f.options.traction_restriction->u = u;
        f.options.traction_restriction->v = v;
        for (unsigned l = 0; l < level; ++l) {
            std::vector<Request> requests;
            for (const auto& leaf : f.background.leaves())
                requests.push_back({leaf.id, Split::Octree});
            test::require(bool(f.background.refine(requests)), "rotation refinement");
        }
        std::ifstream memory("/proc/meminfo");
        std::string line;
        while (std::getline(memory, line)) {
            std::istringstream input(line);
            std::string key;
            std::uint64_t kb{};
            if (input >> key >> kb && key == "MemAvailable:") {
                std::cout << "MemAvailable_MiB=" << kb / 1024 << std::endl;
                test::require(kb >= 4 * 1024 * 1024, "rotation MemAvailable below 4 GiB");
            }
        }
        const auto start = std::chrono::steady_clock::now();
        const auto mesh = build_mesh(f.background, f.geometry);
        test::require(bool(mesh), mesh.error.c_str());
        const auto layout = k2::layout(*mesh.value);
        std::cout << std::setprecision(12) << "rotation_size level=" << level
                  << " degrees=" << argv[2] << " cells=" << mesh.value->cells.size()
                  << " full_mech_DOF=" << 3 * layout.size() << std::endl;
        double full_area = 0, remaining = 0;
        for (std::size_t i = 0; i < mesh.value->faces.size(); ++i) {
            const auto& face = mesh.value->faces[i];
            if (face.owners.size() == 2 && mesh.value->cells[face.owners[0]].material !=
                                               mesh.value->cells[face.owners[1]].material) {
                full_area += face.area;
                const auto measure = restricted_interface_integral(*mesh.value,
                                                                   face,
                                                                   *f.options.traction_restriction,
                                                                   [](const Vec3&) { return 1.; });
                test::require(bool(measure), measure.error.c_str());
                remaining += *measure.value;
            }
        }
        std::cout << "rotation_area level=" << level << " degrees=" << argv[2]
                  << " full_area=" << full_area << " excluded_area=" << full_area - remaining
                  << " remaining_area=" << remaining << std::endl;
        if (argc == 4)
            return 0; // Explicit geometry diagnostic; no mechanical convergence claim.
        const auto heat = solve_heat(*mesh.value, f.heat);
        test::require(bool(heat), heat.error.c_str());
        f.mechanics.delta_temperature.resize(mesh.value->cells.size());
        for (std::size_t e = 0; e < mesh.value->cells.size(); ++e)
            f.mechanics.delta_temperature[e] =
                heat.value->field.value(
                    e, heat.value->projection[e], mesh.value->cells[e].centroid) -
                293.15;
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
        const auto& zone = *f.options.traction_restriction;
        const double r = .25 * (zone.top - zone.bottom);
        const Vec3 lower{-zone.half_u, -zone.half_v, zone.bottom},
            upper{zone.half_u, zone.half_v, zone.top};
        std::vector<Vec3> samples;
        for (std::size_t axis = 0; axis < 3; ++axis)
            for (bool high : {false, true})
                for (std::size_t edge = 0; edge < 3; ++edge)
                    if (edge != axis)
                        for (bool upper_edge : {false, true}) {
                            auto p = (lower + upper) * .5;
                            p[axis] = high ? upper[axis] : lower[axis];
                            p[edge] = upper_edge ? upper[edge] - r : lower[edge] + r;
                            samples.push_back(u * p[0] + v * p[1] + Vec3{0, 0, p[2]});
                        }
        for (double sign : {-1., 1.}) {
            samples.push_back(u * (sign * (zone.half_u + r)) + Vec3{0, 0, zone.bottom});
            samples.push_back(v * (sign * (zone.half_v + r)) + Vec3{0, 0, zone.bottom});
        }
        for (double sx : {-1., 1.})
            for (double sy : {-1., 1.})
                samples.push_back(u * (sx * (zone.half_u + r / std::sqrt(2.))) +
                                  v * (sy * (zone.half_v + r / std::sqrt(2.))) +
                                  Vec3{0, 0, zone.bottom});
        std::size_t found = 0;
        double minimum = std::numeric_limits<double>::infinity(), maximum = 0;
        for (const auto& x : samples)
            for (const auto& face : mesh.value->faces) {
                if (face.owners.size() != 2 ||
                    mesh.value->cells[face.owners[0]].material ==
                        mesh.value->cells[face.owners[1]].material ||
                    std::abs(dot(face.normal, x - face.centroid)) > 1e-12)
                    continue;
                bool inside = true;
                for (std::size_t i = 0; i < face.vertices.size(); ++i) {
                    const auto a = mesh.value->vertices[face.vertices[i]],
                               b = mesh.value
                                       ->vertices[face.vertices[(i + 1) % face.vertices.size()]];
                    inside = inside && dot(cross(b - a, x - a), face.normal) >= -1e-15;
                }
                if (!inside)
                    continue;
                Vec3 t{};
                for (auto e : face.owners) {
                    const auto& poly = state.value->field.quadratic->cells[e];
                    t = t +
                        traction(
                            stress(f.mechanics.materials.at(mesh.value->cells[e].material),
                                   {poly.gradient(x, 0), poly.gradient(x, 1), poly.gradient(x, 2)},
                                   f.mechanics.delta_temperature[e]),
                            face.normal) *
                            .5;
                }
                minimum = std::min(minimum, dot(t, t));
                maximum = std::max(maximum, dot(t, t));
                ++found;
                break;
            }
        const auto rss = process_peak_rss_mib();
        test::require(bool(rss), rss.error.c_str());
        std::cout << "rotation level=" << level << " degrees=" << argv[2]
                  << " mech_DOF=" << state.value->free_dofs.size() << " QT=" << q.value->value[0]
                  << " Qwarp=" << q.value->value[1] << " Qtrac=" << q.value->value[2]
                  << " full_area=" << full_area << " excluded_area=" << full_area - remaining
                  << " remaining_area=" << remaining << " exclusion_boundary_samples=" << found
                  << " requested=" << samples.size() << " integrand_min=" << minimum
                  << " integrand_max=" << maximum
                  << " true_residual=" << state.value->relative_residual
                  << " peakMiB=" << *rss.value << " seconds="
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                  << std::endl;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
