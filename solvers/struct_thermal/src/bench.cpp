#include "chipcae/solvers/struct_thermal/thermal.hpp"
#include "limits.hpp"
#include "mode.hpp"
#include "timing.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <numeric>
#include <sstream>
#include <tuple>

namespace {
using namespace chipcae::solvers::struct_thermal;
using Clock = std::chrono::steady_clock;
using detail::Timer;
using detail::Timing;

int number(std::string_view input) {
    int n = 0;
    const char* end = input.data() + input.size();
    auto r = std::from_chars(input.data(), end, n);
    return r.ec == std::errc{} && r.ptr == end ? n : 0;
}

// Five packets of five layers and an off-grid hot spot from the thin
// prototype. Include a 400 W/(m K) plane and a .04 W/(m K) insulator.
Problem package(int nx, int ny) {
    Problem p;
    for (int i = 0; i <= nx; ++i)
        p.x.push_back(.002 * i / nx);
    for (int j = 0; j <= ny; ++j)
        p.y.push_back(.002 * j / ny);
    p.z.push_back(0);
    for (int k = 0; k < 25; ++k)
        p.z.push_back(p.z.back() + (k / 5 == 2 ? 16e-6 : 8e-6));
    p.materials = {{Tensor::scalar, {.04}},
                   {Tensor::diag3, {150, 90, 1.2}},
                   {Tensor::scalar, {.6}},
                   {Tensor::scalar, {130}},
                   {Tensor::scalar, {400}}};
    p.material.reserve(nx * ny * 25);
    for (int i = 0; i < nx; ++i)
        for (int j = 0; j < ny; ++j) {
            bool island =
                4 * i + 2 >= nx && 4 * i + 2 < 3 * nx && 4 * j + 2 >= ny && 4 * j + 2 < 3 * ny;
            for (std::uint32_t id : {0u, 1u, island ? 3u : 2u, 4u, 2u})
                p.material.insert(p.material.end(), 5, id);
        }
    p.sources = {{{.000673, .000823, p.z[12]}, {.000873, .001023, p.z[13]}, .1}};
    return p;
}

// Native binary benchmark dump, independent of decomposition. This is
// a reproducibility artifact, not a case or receipt schema.
void write_dump(const char* path, const Problem& p, const Result& r) {
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(path, std::ios::binary);
    auto write = [&](const auto& v) {
        file.write(reinterpret_cast<const char*>(v.data()),
                   std::streamsize(v.size() * sizeof(*v.data())));
    };
    write(method);
    write(std::array<std::uint32_t, 4>{std::uint32_t(p.x.size() - 1),
                                       std::uint32_t(p.y.size() - 1),
                                       25,
                                       std::uint32_t(p.materials.size())});
    write(p.x);
    write(p.y);
    write(p.z);
    write(Triple{p.bottom_K, p.ambient_K, p.h});
    for (auto m : p.materials) {
        if (m.tensor == Tensor::scalar)
            m.k.fill(m.k[0]);
        write(m.k);
    }
    write(p.material);
    write(r.op.gx);
    write(r.op.gy);
    write(r.op.gz);
    write(r.op.bottom);
    write(r.rhs);
    write(r.source_W);
    write(r.rise);
    write(r.balance.cell_W);
    write(r.balance.side_W);
    write(Triple{r.true_relative_residual, r.balance.global_W, r.balance.max_cell_W});
    for (std::size_t i = 0; i < r.loads.size(); ++i) {
        write(p.sources[i].lo);
        write(p.sources[i].hi);
        write(Triple{p.sources[i].watts, r.loads[i].watts, r.loads[i].volume});
        write(r.loads[i].geometry_Wm);
        write(r.loads[i].discrete_Wm);
    }
    file.close();
}

// Group and sort only after the original receipt. All text keys and operator
// names are fixed literals or validated choices, never arbitrary user input.
void report(const Timing& stats, const Result& result, const char* mode, double through) {
    using Key = std::tuple<std::string_view, int, int>;
    std::map<Key, std::vector<const Timing::Sample*>> rows;
    std::map<std::string_view, double> totals;
    for (const auto& s : stats.samples) {
        rows[{s.stage, s.level, s.tree}].push_back(&s);
        totals[s.stage] += s.seconds;
    }
    auto gap = [&](double parent, std::initializer_list<std::string_view> children) {
        for (auto child : children)
            parent -= totals[child];
        return parent;
    };
    auto run = std::chrono::system_clock::now().time_since_epoch().count();
    std::ostringstream out;
    out << std::setprecision(15) << R"({"run_id":")" << run << R"(","timing":")"
        << (stats.fine ? "fine" : "coarse") << R"(","operator":")" << mode << R"(","backend":")"
        << Kokkos::DefaultExecutionSpace::name() << R"(","concurrency":)"
        << Kokkos::DefaultExecutionSpace().concurrency() << R"(,"kokkos_version":)"
        << KOKKOS_VERSION << R"(,"mapping_calls":0,"callbacks":false,"iterations":)"
        << result.iterations << R"(,"checks":)" << stats.checks << R"(,"restarts":)"
        << stats.restarts << R"(,"through_audit_s":)" << through << R"(,"through_gap_s":)"
        << gap(through, {"package", "solve"}) << R"(,"solve_gap_s":)"
        << gap(totals["solve"],
               {"validate",
                "fine_setup",
                "assemble",
                "representable",
                "pcg",
                "collect",
                "release",
                "audit"})
        << R"(,"pcg_gap_s":)"
        << gap(totals["pcg"],
               {"hierarchy",
                "build_sparse",
                "pcg_allocate",
                "initial_copy",
                "bb",
                "null_load",
                "step",
                "accept"})
        << R"(,"iteration_gap_s":)"
        << gap(totals["step"] + totals["accept"],
               {"rr",
                "host",
                "true_Ax",
                "true_subtract",
                "actual",
                "restart",
                "v_cycle",
                "rho",
                "direction",
                "Ap",
                "denom",
                "update"})
        << R"(,"output_gap_s":)" << gap(totals["output"], {"write_dump", "max_element", "receipt"});
    if (stats.fine)
        out << R"(,"v_gap_s":)" << gap(totals["v_cycle"], {"cycle_self"});
    out << R"(,"levels":[)";
    for (std::size_t i = 0; i < result.levels; ++i) {
        auto& l = stats.levels[i];
        out << (i ? "," : "") << R"({"level":)" << i << R"(,"columns":)" << l.nx * l.ny
            << R"(,"slots":)" << l.slots;
        if (stats.fine)
            out << R"(,"halo_calls":)" << l.halo_calls << R"(,"halo_copy_calls":)"
                << l.halo_copy_calls << R"(,"copied_columns":)" << l.copied_columns;
        out << '}';
    }
    out << R"(],"rows":[)";
    bool first = true;
    for (const auto& [key, group] : rows) {
        auto [name, level, tree] = key;
        auto& l = stats.levels[std::max(0, level)];
        std::vector<double> values;
        for (auto* s : group)
            values.push_back(s->seconds);
        auto total = std::accumulate(values.begin(), values.end(), 0.);
        std::sort(values.begin(), values.end());
        auto n = values.size();
        out << (first ? "" : ",") << R"({"run_id":")" << run << R"(","stage":")" << name
            << R"(","level":)" << level << R"(,"nx":)" << l.nx << R"(,"ny":)" << l.ny << R"(,"nz":)"
            << l.nz << R"(,"calls":)" << n << R"(,"total_s":)" << total << R"(,"min_s":)"
            << values.front() << R"(,"median_s":)" << .5 * (values[(n - 1) / 2] + values[n / 2])
            << R"(,"max_s":)" << values.back();
        if (tree >= 0)
            out << R"(,"tree_depth":)" << tree;
        if (stats.fine) {
            out << R"(,"samples":[)";
            for (auto* s : group)
                out << (s == group.front() ? "[" : ",[") << s->step << ',' << s->seconds << ']';
            out << ']';
        }
        out << '}';
        first = false;
    }
    std::cerr << out.str() << "]}\n";
}
} // namespace

int main(int argc, char** argv) try {
    if (argc < 5) {
        std::cerr << "usage: struct_thermal_bench nx ny partitions_per_axis dump.bin "
                     "[stencil|sparse|matrix-free] [--max-cells N] [--power-W W] [--timing "
                     "off|coarse|fine]\n";
        return 2;
    }
    int nx = number(argv[1]), ny = number(argv[2]), n = number(argv[3]);
    Options opts;
    opts.measure_products = true;
    const char* mode = "stencil";
    std::string_view granularity = "coarse";
    double power = .1;
    for (int i = 5; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--max-cells")
            opts.max_cells = detail::argument<std::size_t>(i, argc, argv);
        else if (arg == "--power-W")
            power = detail::argument<double>(i, argc, argv);
        else if (arg == "--timing") {
            if (++i == argc)
                throw std::invalid_argument("missing timing mode");
            granularity = argv[i];
            if (granularity != "off" && granularity != "coarse" && granularity != "fine")
                throw std::invalid_argument("expected off, coarse or fine");
        } else if (i == 5)
            mode = argv[i];
        else
            throw std::invalid_argument("unknown benchmark option");
    }
    if (nx < 4 || ny < 4 || nx > 1000 || ny > 1000 || n < 1 || n > std::min({16, nx, ny}) ||
        !detail::dimensions(nx, ny, 25, opts.max_cells, n, n) || power < 0) {
        std::cerr << "invalid benchmark dimensions or partition count\n";
        return 2;
    }
    opts.op = detail::parse_operator(mode);
    Timing stats;
    Timing* timing = granularity == "off" ? nullptr : &stats;
    stats.fine = granularity == "fine";
    // At most 21 levels for the 1000 x 1000 bench limit. Reserve for all
    // steps, including up to four reductions per step and a final check.
    if (timing)
        stats.samples.reserve(1024 + (opts.max_iterations + 1) * (stats.fine ? 320 : 20));
    Timer init(timing, "kokkos_init");
    Kokkos::ScopeGuard guard;
    auto start = Clock::now();
    init.stop();
    Timer stage(timing, "package");
    auto p = package(nx, ny);
    p.sources.front().watts = power;
    opts.blocks = {n, n, 1};
    stage.next("solve");
    auto solution = detail::solve_impl(p, opts, timing);
    stage.stop();
    if (!solution) {
        std::cerr << solution.error().path << ' ' << solution.error().reason << '\n';
        return 1;
    }
    auto solved = Clock::now();
    Timer output(timing, "output");
    Timer write(timing, "write_dump");
    const auto& r = solution.value();
    try {
        write_dump(argv[4], p, r);
    } catch (const std::ios_base::failure& e) {
        std::cerr << "write failed: " << e.what() << '\n';
        return 3;
    }
    write.stop();
    Timer receipt(timing, "receipt");
    auto peak = [&] {
        receipt.pause();
        Timer scan(timing, "max_element");
        auto value = p.bottom_K + *std::max_element(r.rise.begin(), r.rise.end());
        scan.stop();
        receipt.resume();
        return value;
    };
    auto& a = r.balance;
    std::cout << std::setprecision(16) << method << " operator=" << mode
              << " backend=" << Kokkos::DefaultExecutionSpace::name()
              << " concurrency=" << Kokkos::DefaultExecutionSpace().concurrency()
              << " blocks=" << n * n << " cells=" << r.rise.size() << " levels=" << r.levels
              << " iterations=" << r.iterations << " residual=" << r.true_relative_residual
              << " max_cell_W=" << a.max_cell_W << " global_W=" << a.global_W
              << " jump_W=" << a.max_jump_W << " robin_W=" << a.max_robin_error_W
              << " input_W=" << a.input_W << " injected_W=" << a.injected_W
              << " bottom_W=" << a.side_W[4] << " top_W=" << a.side_W[5] << " peak_K=" << peak()
              << " median_apply_s=" << r.median_apply_s << " operator_bytes=" << r.operator_bytes
              << " through_audit_s=" << std::chrono::duration<double>(solved - start).count()
              << " output_s=" << std::chrono::duration<double>(Clock::now() - solved).count()
              << '\n';
    receipt.stop();
    output.stop();
    if (timing)
        report(stats, r, mode, std::chrono::duration<double>(solved - start).count());
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}
