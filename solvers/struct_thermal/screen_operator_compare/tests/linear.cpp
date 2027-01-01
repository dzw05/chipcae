// Independent uniform-grid fixture. A cubic cell has G=k*d internally,
// 2*k*d at a prescribed temperature, and zero on insulated outer sides.
#include "backend_v1.hpp"
#include "check.hpp"
#include "core_build.hpp"

#include <iomanip>
#include <set>

namespace {
using namespace acceptance;
constexpr double width = 0x1p-10, conductivity = 1, bottom = 300, top = 301;
constexpr double g = conductivity * width;

Plan linear(std::size_t nx, std::size_t ny, std::size_t nz, std::string scenario) {
    Plan plan{};
    auto& grid = plan.grid;
    grid.reference_K = grid.bottom_K = bottom;
    grid.ambient_K = top;
    // The core exposes only a series film. 2^-90 added to 2^-11 is exactly
    // 2^-11 in binary64. Check the actual boundary rows and RHS bit for bit.
    grid.h_W_m2K = 0x1p90;
    const std::array dims{nx, ny, nz};
    for (int i = 0; i < 3; ++i)
        for (std::size_t j = 0; j <= dims[i]; ++j)
            grid.axes_m[i].push_back(j * width);
    grid.k_W_mK.assign(nx * ny * nz, Triple{conductivity, conductivity, conductivity});
    plan.probes.push_back(uniform_probe(nx * ny * nz));
    plan.power_scales = {1};
    if (scenario != "cold")
        plan.power_scales.push_back(scenario == "multi_rhs" ? .5 : 1.);
    plan.scenario = scenario;
    return plan;
}

void run(std::size_t nx, std::size_t ny, std::size_t nz, const char* scenario) {
    const auto plan = linear(nx, ny, nz, scenario);
    const auto n = nx * ny * nz;
    const auto& x = plan.probes.front();
    // Compute Ax and |A||x| before calling the subject, in contract order.
    Field ax(n);
    long double square = 0, absolute_square = 0;
    for (std::size_t c = 0; c < n; ++c) {
        double absolute = 0;
        auto connection = [&](std::size_t j) {
            ax[c] += g * (x[c] - x[j]);
            absolute += g * (std::abs(x[c]) + std::abs(x[j]));
        };
        if (c / nz % nx)
            connection(c - nz);
        if (c / nz % nx + 1 < nx)
            connection(c + nz);
        if (c / (nz * nx))
            connection(c - nx * nz);
        if (c / (nz * nx) + 1 < ny)
            connection(c + nx * nz);
        if (c % nz)
            connection(c - 1);
        if (c % nz + 1 < nz)
            connection(c + 1);
        if (!(c % nz) || c % nz + 1 == nz) {
            ax[c] += 2 * g * x[c];
            absolute += 2 * g * std::abs(x[c]);
        }
        square += ax[c] * ax[c];
        absolute_square += absolute * absolute;
    }
    const auto rho = std::sqrt(absolute_square / square);
    const auto report = subject::compare(plan);
    std::cout << "group cells=" << n << " shape=" << nx << "x" << ny << "x" << nz
              << " scenario=" << scenario << " seed=" << probe_seed << " rho=" << rho
              << " parent_peak_rss_bytes=" << report.peak_rss_bytes
              << " wall_s=" << report.elapsed_s << " status=" << report.status
              << " error=" << report.failure << '\n';
    bool ok = report.status == "UNVERIFIED" && report.matched.size() == 3 && attainable(rho);
    std::set<std::size_t> processes;
    for (std::size_t i = 0; i < report.matched.size(); ++i) {
        const auto& row = report.matched[i];
        const auto& m = row.measured;
        std::cout << "CPU cells=" << n << " scenario=" << scenario << " mode=" << row.mode
                  << " pid=" << m.process << " hardware=" << m.hardware
                  << " compiler=" << m.compiler << " backend=" << m.backend
                  << " threads=" << m.threads << " precision=" << m.precision << " pc=" << m.pc
                  << " hierarchy=" << m.hierarchy << " preparations=" << m.preparations
                  << " pc_builds=" << m.pc_builds << " sparse_builds=" << m.sparse_builds
                  << " applies=" << m.applies << " solves=" << m.solves << " setup_s=" << m.setup_s
                  << " sparse_build_s=" << m.sparse_build_s << " pc_s=" << m.pc_s
                  << " apply_s=" << m.apply_s << " solve_inclusive_s=" << m.solve_s
                  << " audit_s=" << m.audit_s << " wall_s=" << m.wall_s
                  << " peak_rss_bytes=" << m.peak_rss_bytes
                  << " exchange_bytes=" << m.exchange_bytes.value_or(0)
                  << " sha=" << m.solver_revision << '\n';
        ok &= processes.insert(m.process).second && row.mode == modes[i] &&
              m.solver_revision == core_revision && row.applied_to == plan.probes &&
              row.solutions.size() == plan.power_scales.size();
        if (n == 1000000)
            ok &= m.peak_rss_bytes > 0 && m.peak_rss_bytes <= 1073741824 &&
                  report.peak_rss_bytes <= 1073741824;
        if (row.ax_W.empty()) {
            ok = false;
            continue;
        }
        auto product = [&](const char* name, const Field& reference) {
            const auto test = compare_ax(reference, row.ax_W.front());
            std::cout << "Ax " << name << " vs " << row.mode
                      << " rel=" << test.difference.relative_l2.value_or(absent) << " "
                      << test.status << '\n';
            ok &= test.status == "PASS";
        };
        product("formula", ax);
        for (std::size_t j = 0; j < i; ++j)
            product(report.matched[j].mode.c_str(), report.matched[j].ax_W.at(0));
        for (std::size_t j = 0; j < nx * ny; ++j)
            ok &= same_bits(row.conductance.top.at(j), 2 * g) &&
                  same_bits(row.conductance.bottom.at(j), 2 * g);
        for (const auto& s : row.solutions) {
            const double delta = (top - bottom) * s.power_scale;
            const double density = -conductivity * delta / (nz * width);
            double dt = 0, dq = 0;
            std::cout << "solve scale=" << s.power_scale << " iterations=" << s.iterations
                      << " native=" << s.native_relative.value_or(absent)
                      << " original=" << s.audit.original_relative << " " << s.gates.residual
                      << " cell_W=" << s.audit.cell_W << " " << s.gates.cell
                      << " global_W=" << s.audit.global_W << " " << s.gates.global;
            for (int d = 0; d < 4; ++d)
                std::cout << " side_W=" << s.audit.sides_W[d].value_or(absent) << " "
                          << s.gates.sides[d];
            std::cout << " independent=" << s.replay_relative << " "
                      << (s.replay_relative <= 1e-12 ? "PASS" : "FAIL") << " error=" << s.failure
                      << '\n';
            ok &= s.native_audit && s.native_converged && s.replay_relative <= 1e-12 &&
                  s.gates.overall == "UNVERIFIED";
            if (s.temperature_K.size() != n) {
                ok = false;
                continue;
            }
            for (std::size_t c = 0; c < n; ++c) {
                const auto k = c % nz;
                const double expected = bottom + delta * (k + .5) / nz;
                ok &= same_bits(s.source_W.at(c), 0.) &&
                      same_bits(s.rhs_W.at(c), k + 1 == nz ? 2 * g * delta : 0.);
                dt = std::max(dt, std::abs(s.temperature_K[c] - expected));
                for (int d = 0; d < 6; ++d) {
                    double q = d == 5 ? density : d == 4 ? -density : 0;
                    dq = std::max(dq, std::abs(s.flux_W.at(6 * c + d) / (width * width) - q));
                }
            }
            std::cout << "T_first_K=" << s.temperature_K.front()
                      << " T_last_K=" << s.temperature_K.back() << " max_abs_T_error_K=" << dt
                      << " q_z_W_m2=" << density << " max_abs_q_error_W_m2=" << dq << '\n';
        }
    }
    require(ok, "linear comparison, boundary, residual or RSS failure");
}
} // namespace

int main(int argc, char** argv) {
    using namespace acceptance;
    std::cout << std::setprecision(17) << "command=";
    for (int i = 0; i < argc; ++i)
        std::cout << argv[i] << ' ';
    std::cout << "\n" << core_build << "\n";
    Suite suite;
    if (argc != 2)
        return 2;
    if (std::string_view(argv[1]) == "million") {
        suite.test("million", [] { run(100, 100, 100, "cold"); });
    } else if (std::string_view(argv[1]) == "scales") {
        for (auto scenario : scenarios) {
            suite.test("5000", [&] { run(20, 25, 10, scenario); });
            suite.test("50000", [&] { run(50, 50, 20, scenario); });
            suite.test("100000", [&] { run(50, 100, 20, scenario); });
        }
    } else
        return 2;
    return suite.runs > 0 && !suite.failures ? 0 : 1;
}
