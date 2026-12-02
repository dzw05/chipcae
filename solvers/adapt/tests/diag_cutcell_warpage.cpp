#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>

using namespace package_study;
namespace {
void memory_check() {
    std::ifstream mem("/proc/meminfo");
    std::string line;
    while (std::getline(mem, line)) {
        std::istringstream input(line);
        std::string key;
        std::uint64_t kb = 0;
        if (input >> key >> kb && key == "MemAvailable:") {
            std::cout << "MemAvailable_MiB=" << kb / 1024 << std::endl;
            test::require(kb >= 4 * 1024 * 1024, "MemAvailable below 4 GiB");
            return;
        }
    }
    throw std::runtime_error("MemAvailable unavailable");
}
void surface(std::size_t level,
             const Mesh& m,
             const Solution& u,
             const QoiValues& q,
             std::span<const Request> marked) {
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& x = m.vertices[q.warp_vertices[i]];
        double h = std::numeric_limits<double>::infinity();
        Vec3 size{};
        const auto leaves = m.background.locate(x, 1e-14);
        test::require(bool(leaves), leaves.error.c_str());
        for (auto id : *leaves.value) {
            const auto leaf =
                std::lower_bound(m.background.leaves().begin(),
                                 m.background.leaves().end(),
                                 id,
                                 [](const Leaf& l, std::uint64_t key) { return l.id < key; });
            const auto d = leaf->box.upper - leaf->box.lower;
            const double candidate = std::cbrt(d[0] * d[1] * d[2]);
            if (candidate < h) {
                h = candidate;
                size = d;
            }
        }
        const bool sx = std::abs(std::abs(x[0]) - .005) < 1e-14;
        const bool sy = std::abs(std::abs(x[1]) - .005) < 1e-14;
        std::cout << "extremum " << level << ' ' << (i == 0 ? "max" : "min") << ' '
                  << (x[0] + .005) * 1000 << ' ' << (x[1] + .005) * 1000 << ' ' << x[2] * 1000
                  << ' ' << q.warp_extrema[i] << " h_mm=" << h * 1000 << " hx_mm=" << size[0] * 1000
                  << " hy_mm=" << size[1] * 1000 << " hz_mm=" << size[2] * 1000
                  << " side=" << (sx || sy) << " corner=" << (sx && sy) << '\n';
    }
    double duality = 0;
    for (std::size_t i = 0; i < u.field.nodal.size(); ++i)
        duality += q.derivative[1][i] * u.field.nodal[i];
    std::cout << "warp_duality " << level << " load_dot_u=" << duality << " PV=" << q.value[1]
              << " relative_mismatch=" << std::abs(duality - q.value[1]) / std::abs(q.value[1])
              << '\n';
    std::size_t top = 0, side = 0, die = 0;
    const double a = 17 * std::numbers::pi / 180;
    const Vec3 axis_u{std::cos(a), std::sin(a), 0}, axis_v{-std::sin(a), std::cos(a), 0};
    for (const auto& request : marked) {
        const auto leaf =
            std::lower_bound(m.background.leaves().begin(),
                             m.background.leaves().end(),
                             request.id,
                             [](const Leaf& l, std::uint64_t key) { return l.id < key; });
        const auto& b = leaf->box;
        top += std::abs(b.upper[2] - .0012) < 1e-14;
        bool touches_side = false, touches_die = false;
        for (std::size_t d = 0; d < 2; ++d)
            touches_side = touches_side || std::abs(b.lower[d] + .005) < 1e-14 ||
                           std::abs(b.upper[d] - .005) < 1e-14;
        for (int su : {-1, 1})
            for (int sv : {-1, 1})
                for (double z : {.0006, .001}) {
                    const auto point = axis_u * (.003 * su) + axis_v * (.003 * sv) + Vec3{0, 0, z};
                    bool inside = true;
                    for (std::size_t d = 0; d < 3; ++d)
                        inside = inside && point[d] >= b.lower[d] - 1e-14 &&
                                 point[d] <= b.upper[d] + 1e-14;
                    touches_die = touches_die || inside;
                }
        side += touches_side;
        die += touches_die;
    }
    const double n = static_cast<double>(marked.size());
    std::cout << "marked " << level << ' ' << marked.size() << " top=" << (n > 0 ? top / n : 0)
              << " side=" << (n > 0 ? side / n : 0) << " die_corner=" << (n > 0 ? die / n : 0)
              << '\n';
    std::set<std::size_t> boundary;
    for (const auto& f : m.faces)
        if (f.owners.size() == 1)
            for (auto v : f.vertices) {
                const auto& x = m.vertices[v];
                if (std::abs(x[2] - .0012) < 1e-14 && (std::abs(std::abs(x[0]) - .005) < 1e-14 ||
                                                       std::abs(std::abs(x[1]) - .005) < 1e-14))
                    boundary.insert(v);
            }
    for (auto v : boundary) {
        const auto& x = m.vertices[v];
        const double removed = u.field.nodal[3 * v + 2] -
                               dot(q.top_plane, Vec3{1, (x[0] + .005) / .01, (x[1] + .005) / .01});
        std::cout << "boundary " << level << ' ' << (x[0] + .005) * 1000 << ' '
                  << (x[1] + .005) * 1000 << ' ' << removed << '\n';
    }
    std::cout << std::flush;
}
void row(const LoopLevel& r) {
    std::cout << "level " << r.level << ' ' << r.cells << ' ' << r.mechanics_free_dofs;
    for (double q : r.qoi)
        std::cout << ' ' << q;
    for (double e : r.eta)
        std::cout << ' ' << e;
    for (double rho : r.rho)
        std::cout << ' ' << rho;
    for (const auto& g : r.gci) {
        if (g)
            std::cout << ' ' << g->value << ':' << g->oscillatory;
        else
            std::cout << " pending";
    }
    std::cout << ' ' << r.peak_rss_mib << ' ' << r.wall_seconds << " reason=" << r.stop_reason
              << std::endl;
}
} // namespace
int main(int argc, char** argv) {
    try {
        test::require(argc == 3, "usage: diagnostic adaptive|uniform|merge level");
        const std::string mode = argv[1];
        const auto level = static_cast<std::size_t>(std::stoul(argv[2]));
        std::cout << std::setprecision(12);
        memory_check();
        Fixture f;
        const auto start = std::chrono::steady_clock::now();
        if (mode == "adaptive") {
            f.options.maximum_levels = level;
            const auto observer = [start](const LoopLevel& r,
                                          const Mesh& mesh,
                                          const Solution& u,
                                          const QoiValues& q,
                                          std::span<const Request> marked) {
                surface(r.level, mesh, u, q, marked);
                memory_check();
                const auto elapsed =
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                test::require(elapsed < 540 && r.peak_rss_mib < 12000,
                              "short diagnostic time/memory ceiling");
            };
            const auto result =
                run_loop(f.background, f.geometry, f.heat, f.mechanics, f.options, row, observer);
            test::require(bool(result), result.error.c_str());
            return 0;
        }
        test::require(mode == "uniform" || mode == "merge", "unknown study");
        for (std::size_t l = 0; l < level; ++l) {
            auto next = f.background.uniformly_refined();
            test::require(bool(next), next.error.c_str());
            f.background = std::move(*next.value);
        }
        for (double theta : {.25, .1}) {
            if (mode == "uniform" && theta < .2)
                break;
            auto mesh = build_mesh(f.background, f.geometry, theta);
            test::require(bool(mesh), mesh.error.c_str());
            auto heat = solve_heat(*mesh.value, f.heat);
            test::require(bool(heat), heat.error.c_str());
            f.mechanics.delta_temperature.resize(mesh.value->cells.size());
            for (std::size_t e = 0; e < mesh.value->cells.size(); ++e)
                f.mechanics.delta_temperature[e] =
                    heat.value->field.value(
                        e, heat.value->projection[e], mesh.value->cells[e].centroid) -
                    293.15;
            auto mech = solve_mechanics(*mesh.value, f.mechanics);
            test::require(bool(mech), mech.error.c_str());
            auto q = quantities(*mesh.value,
                                f.heat,
                                f.mechanics,
                                *heat.value,
                                *mech.value,
                                293.15,
                                &*f.options.traction_restriction);
            test::require(bool(q), q.error.c_str());
            const auto rss = process_peak_rss_mib();
            test::require(bool(rss), rss.error.c_str());
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            std::cout << "uniform " << level << " theta=" << theta
                      << " leaves=" << f.background.leaves().size()
                      << " cells=" << mesh.value->cells.size()
                      << " mech_DOF=" << mech.value->free_dofs.size() << " QT=" << q.value->value[0]
                      << " Qw=" << q.value->value[1] << " Qtr=" << q.value->value[2]
                      << " peakMiB=" << *rss.value << " seconds=" << seconds << '\n';
            surface(level, *mesh.value, *mech.value, *q.value, {});
            if (mode == "merge") {
                // Transfer from the coarser mesh exercises the real warm-start path.
                Fixture coarse;
                auto cm = build_mesh(coarse.background, coarse.geometry, theta);
                test::require(bool(cm), cm.error.c_str());
                auto ct = solve_heat(*cm.value, coarse.heat);
                test::require(bool(ct), ct.error.c_str());
                coarse.mechanics.delta_temperature.resize(cm.value->cells.size());
                for (std::size_t e = 0; e < cm.value->cells.size(); ++e)
                    coarse.mechanics.delta_temperature[e] =
                        ct.value->field.value(
                            e, ct.value->projection[e], cm.value->cells[e].centroid) -
                        293.15;
                auto cu = solve_mechanics(*cm.value, coarse.mechanics);
                test::require(bool(cu), cu.error.c_str());
                auto wt = transfer(*cm.value, *ct.value, *mesh.value);
                auto wu = transfer(*cm.value, *cu.value, *mesh.value);
                test::require(bool(wt) && bool(wu), "coarse field transfer");
                auto warm_t = solve_heat(*mesh.value, f.heat, *wt.value);
                // Freeze the thermal load to isolate mechanics warm-start sensitivity.
                auto warm_u = solve_mechanics(*mesh.value, f.mechanics, *wu.value);
                test::require(bool(warm_t) && bool(warm_u), "warm-start solve");
                double dt = 0, du = 0;
                for (std::size_t v = 0; v < mesh.value->vertices.size(); ++v)
                    dt = std::max(
                        dt, std::abs(heat.value->field.nodal[v] - warm_t.value->field.nodal[v]));
                for (std::size_t v = 0; v < mech.value->field.nodal.size(); ++v)
                    du = std::max(
                        du, std::abs(mech.value->field.nodal[v] - warm_u.value->field.nodal[v]));
                std::cout << "warm theta=" << theta << " max_dT=" << dt << " max_du=" << du
                          << " heat_res=" << heat.value->relative_residual << ','
                          << warm_t.value->relative_residual
                          << " mech_res=" << mech.value->relative_residual << ','
                          << warm_u.value->relative_residual << std::endl;
            }
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
