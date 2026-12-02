#include "chipcae/adapt/cutcell/vem2.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>

using namespace package_study;
namespace {
void memory_check() {
    std::ifstream mem("/proc/meminfo");
    std::string line;
    while (std::getline(mem, line)) {
        std::istringstream in(line);
        std::string key;
        std::uint64_t kb = 0;
        if (in >> key >> kb && key == "MemAvailable:") {
            std::cout << "MemAvailable_MiB=" << kb / 1024 << std::endl;
            test::require(kb >= 4 * 1024 * 1024, "MemAvailable below 4 GiB");
            return;
        }
    }
    throw std::runtime_error("MemAvailable unavailable");
}
void split_all(Background& bg, Split split) {
    std::vector<Request> requests;
    for (const auto& leaf : bg.leaves())
        requests.push_back({leaf.id, split});
    const auto result = bg.refine(requests);
    test::require(bool(result), result.error.c_str());
}
void package(const std::string& mode) {
    Fixture f;
    for (unsigned l = 0; l < (mode == "merge" ? 3U : 2U); ++l)
        split_all(f.background, Split::Octree);
    if (mode == "z1" || mode == "z2") {
        split_all(f.background, Split::Thickness);
        if (mode == "z2")
            split_all(f.background, Split::Thickness);
    } else if (mode == "xy1") {
        split_all(f.background, Split::InPlane);
    } else if (mode == "corners") {
        const auto& r = *f.options.traction_restriction;
        for (unsigned l = 0; l < 2; ++l) {
            std::vector<Request> requests;
            for (const auto& leaf : f.background.leaves()) {
                bool close = false;
                for (int a : {-1, 1})
                    for (int b : {-1, 1})
                        for (double z : {.0006, .001}) {
                            const auto p = r.u * (.003 * a) + r.v * (.003 * b) + Vec3{0, 0, z};
                            double d2 = 0;
                            for (std::size_t d = 0; d < 3; ++d) {
                                const double dx =
                                    p[d] - std::clamp(p[d], leaf.box.lower[d], leaf.box.upper[d]);
                                d2 += dx * dx;
                            }
                            close = close || d2 <= .0005 * .0005;
                        }
                if (close)
                    requests.push_back({leaf.id, Split::Octree});
            }
            std::cout << "corner_grade " << l << " requested=" << requests.size() << std::endl;
            const auto result = f.background.refine(requests);
            test::require(bool(result), result.error.c_str());
        }
    } else if (mode == "rotation0") {
        const Vec3 u{1, 0, 0}, v{0, 1, 0};
        f.geometry.regions[0].planes[0].normal = u;
        f.geometry.regions[0].planes[1].normal = -u;
        f.geometry.regions[0].planes[2].normal = v;
        f.geometry.regions[0].planes[3].normal = -v;
        f.options.traction_restriction->u = u;
        f.options.traction_restriction->v = v;
    } else {
        test::require(mode == "base" || mode == "merge", "unknown package mode");
    }
    for (double theta : {.25, .1}) {
        if (mode != "merge" && theta < .2)
            break;
        memory_check();
        const auto start = std::chrono::steady_clock::now();
        const auto mesh = build_mesh(f.background, f.geometry, theta);
        test::require(bool(mesh), mesh.error.c_str());
        const auto heat = solve_heat(*mesh.value, f.heat);
        test::require(bool(heat), heat.error.c_str());
        f.mechanics.delta_temperature.resize(mesh.value->cells.size());
        for (std::size_t e = 0; e < mesh.value->cells.size(); ++e)
            f.mechanics.delta_temperature[e] =
                heat.value->field.value(
                    e, heat.value->projection[e], mesh.value->cells[e].centroid) -
                293.15;
        const auto u = solve_mechanics(*mesh.value, f.mechanics);
        test::require(bool(u), u.error.c_str());
        const auto q = quantities(*mesh.value,
                                  f.heat,
                                  f.mechanics,
                                  *heat.value,
                                  *u.value,
                                  293.15,
                                  &*f.options.traction_restriction);
        test::require(bool(q), q.error.c_str());
        // Uniform DeltaT removes the thermal discretisation from the comparison.
        std::fill(f.mechanics.delta_temperature.begin(), f.mechanics.delta_temperature.end(), 1.);
        const auto uniform_u = solve_mechanics(*mesh.value, f.mechanics);
        test::require(bool(uniform_u), uniform_u.error.c_str());
        const auto uniform_q = quantities(*mesh.value,
                                          f.heat,
                                          f.mechanics,
                                          *heat.value,
                                          *uniform_u.value,
                                          293.15,
                                          &*f.options.traction_restriction);
        test::require(bool(uniform_q), uniform_q.error.c_str());
        const auto rss = process_peak_rss_mib();
        test::require(bool(rss), rss.error.c_str());
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::cout << "package " << mode << " theta=" << theta
                  << " leaves=" << f.background.leaves().size()
                  << " cells=" << mesh.value->cells.size()
                  << " mech_DOF=" << u.value->free_dofs.size() << " QT=" << q.value->value[0]
                  << " Qw=" << q.value->value[1] << " Qtr=" << q.value->value[2]
                  << " Qw_DeltaT1=" << uniform_q.value->value[1] << " peakMiB=" << *rss.value
                  << " seconds=" << seconds << std::endl;
        test::require(seconds < 540 && *rss.value < 4096, "fixed study resource ceiling");
    }
}
void strip(unsigned layers, unsigned nx, bool quadratic) {
    // Long strip, plane strain in y, nu=0 so E is the uniaxial modulus.
    // Timoshenko (1925), DOI 10.1364/JOSA.11.000233. Independently derive
    // epsilon0 and kappa from [A B; B D]{epsilon0,kappa}={N_T,M_T}.
    constexpr double length = .02, width = .001, t = .0005, dt = 1;
    constexpr double e1 = 20e9, e2 = 130e9, a1 = 17e-6, a2 = 2.6e-6;
    const double A = (e1 + e2) * t, B = (e2 - e1) * t * t / 2, D = (e1 + e2) * t * t * t / 3;
    const double N = (e1 * a1 + e2 * a2) * t * dt, M = (e2 * a2 - e1 * a1) * t * t * dt / 2;
    const double kappa = (A * M - B * N) / (A * D - B * B);
    Geometry g;
    g.domain = {{0, 0, -t}, {length, width, t}};
    g.regions = {{1, {{{0, 0, 1}, 0}}}, {2, {}}};
    std::array<std::vector<double>, 3> seed;
    for (unsigned i = 0; i <= nx; ++i)
        seed[0].push_back(length * i / nx);
    seed[1] = {0, width};
    for (unsigned i = 0; i <= 2 * layers; ++i)
        seed[2].push_back(-t + t * i / layers);
    auto bg = Background::create(g.domain, seed, 100000, {0});
    test::require(bool(bg), bg.error.c_str());
    const auto mesh = build_mesh(*bg.value, g);
    test::require(bool(mesh), mesh.error.c_str());
    MechanicsProblem p;
    p.materials = {{1, {1, e1, 0, a1}}, {2, {1, e2, 0, a2}}};
    p.delta_temperature.assign(mesh.value->cells.size(), dt);
    p.dirichlet = [](std::size_t, const Vec3& x, std::size_t d) -> std::optional<double> {
        if (d == 1 || (d == 0 && std::abs(x[0]) < 1e-14) ||
            (d == 2 && std::abs(x[0]) < 1e-14 && std::abs(x[2] + t) < 1e-14))
            return 0;
        return std::nullopt;
    };
    const auto start = std::chrono::steady_clock::now();
    std::vector<double> nodal(3 * mesh.value->vertices.size());
    std::size_t free_dofs = 0;
    double residual = 0;
    if (quadratic) {
        k2::Problem problem;
        problem.verification_direct = true;
        problem.materials = p.materials;
        problem.delta_temperature = p.delta_temperature;
        problem.dirichlet = [&](const Vec3& x, std::size_t d) { return p.dirichlet(0, x, d); };
        const auto u = k2::solve_mechanics(*mesh.value, problem);
        test::require(bool(u), u.error.c_str());
        for (std::size_t i = 0; i < u.value->dofs.size(); ++i)
            if (u.value->dofs[i].kind == k2::DofKind::Vertex)
                for (std::size_t d = 0; d < 3; ++d)
                    nodal[3 * u.value->dofs[i].entity + d] = u.value->values[3 * i + d];
        free_dofs = u.value->free_dofs;
        residual = u.value->relative_residual;
    } else {
        const auto u = solve_mechanics(*mesh.value, p);
        test::require(bool(u), u.error.c_str());
        nodal = u.value->field.nodal;
        free_dofs = u.value->free_dofs.size();
        residual = u.value->relative_residual;
    }
    const auto at = [&](double x) {
        for (std::size_t v = 0; v < mesh.value->vertices.size(); ++v) {
            const auto& pnt = mesh.value->vertices[v];
            if (std::abs(pnt[0] - x) < 1e-14 && std::abs(pnt[1]) < 1e-14 &&
                std::abs(pnt[2] - t) < 1e-14)
                return nodal[3 * v + 2];
        }
        throw std::runtime_error("strip sample vertex missing");
    };
    constexpr double mid = length / 2, dx = length / 8;
    const double curvature = -(at(mid - dx) - 2 * at(mid) + at(mid + dx)) / (dx * dx);
    // Remove the free rigid tilt and offset using a centred second difference.
    const double sag = at(mid) - (at(mid - dx) + at(mid + dx)) / 2;
    const auto rss = process_peak_rss_mib();
    test::require(bool(rss), rss.error.c_str());
    std::cout << "strip order=" << (quadratic ? 2 : 1) << " layers_per_material=" << layers
              << " nx=" << nx << " cells=" << mesh.value->cells.size() << " mech_DOF=" << free_dofs
              << " kappa=" << curvature << " analytic_kappa=" << kappa
              << " ratio=" << curvature / kappa << " mid_sag=" << sag
              << " analytic_sag=" << kappa * dx * dx / 2 << " residual=" << residual
              << " peakMiB=" << *rss.value << " seconds="
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
              << std::endl;
}
} // namespace
int main(int argc, char** argv) {
    try {
        test::require(
            argc >= 2,
            "usage: diagnostic base|z1|z2|xy1|corners|rotation0|merge|strip|strip2 [n] [nx]");
        std::cout << std::setprecision(12);
        memory_check();
        const std::string mode = argv[1];
        if (mode == "strip" || mode == "strip2") {
            test::require(argc == 3 || argc == 4, "strip requires elements per material [nx]");
            const auto layers = static_cast<unsigned>(std::stoul(argv[2]));
            test::require(layers > 0 && layers <= 32, "strip layer count outside study range");
            const auto nx = argc == 4 ? static_cast<unsigned>(std::stoul(argv[3])) : 64U;
            test::require(nx >= 16 && nx <= 64 && nx % 16 == 0, "strip nx outside study range");
            strip(layers, nx, mode == "strip2");
        } else {
            package(mode);
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
