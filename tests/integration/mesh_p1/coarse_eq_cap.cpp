#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif
#include "support.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <sys/resource.h>
#include <sys/wait.h>
#ifdef CHIPCAE_TEST_JSONCONS
#include <jsoncons/json.hpp>
#endif

using namespace chipcae::mesh;
using k1::expect;
namespace fs = std::filesystem;
namespace {
int failures = 0;
template <class F>
void check(const std::string& name, F test) {
    try {
        test();
        std::cout << "PASS " << name << '\n';
    } catch (const std::exception& e) {
        ++failures;
        std::cerr << "FAIL " << name << ": " << e.what() << '\n';
    }
}
bool cap_warning(const std::vector<std::string>& warnings) {
    return std::any_of(warnings.begin(), warnings.end(), [](const auto& w) {
        return w.find("coarse equations exceed n_cap") != std::string::npos;
    });
}
void same(const HexMeshArrays& a, const HexMeshArrays& b) {
    // Exact floating equality is the brief's compatibility contract.
    expect(a.axes == b.axes && a.vertices == b.vertices && a.hex == b.hex &&
               a.attribute == b.attribute && a.partitioning == b.partitioning &&
               a.elem_gid == b.elem_gid,
           "mesh arrays equal element for element");
    const auto& x = a.grid_report;
    const auto& y = b.grid_report;
    expect(x.levels == y.levels && x.rule == y.rule && x.N_L == y.N_L &&
               x.auto_selected == y.auto_selected && x.padding == y.padding &&
               x.warnings == y.warnings,
           "specified report fields exactly equal");
}
HexMeshArrays build(const StackModel& s, const GridOptions& o) {
    auto m = build_tensor_grid(s, o);
    if (!m)
        throw std::runtime_error(m.error().path + ": " + m.error().reason);
    return std::move(m.value());
}
std::size_t equations(const LevelCandidate& c, std::size_t nz) {
    return 3 * (2 * c.nx0 + 1) * (2 * c.ny0 + 1) * (2 * nz + 1);
}
void library() {
    const auto s = k1::stack();
    auto o = k1::options();
    // Test-local allowance: the region spacing makes 32x32 request 128x128x4 cells.
    o.cell_budget = 1000000;
    o.levels = 0;
    o.ranks = 1;
    std::size_t nz = 0;
    for (const auto& layer : s.layers)
        nz += static_cast<std::size_t>(layer.n_elem_min);
    std::vector<LevelCandidate> eligible;
    for (int n : {32, 48, 64}) {
        o.nx = o.ny = n;
        auto candidates = hierarchy_candidates(s, o);
        expect(bool(candidates), "hierarchy_candidates succeeds");
        eligible.clear();
        std::cout << "Measured nx=ny=" << n << " candidates: L nx0 ny0 feasible N_L\n";
        for (const auto& c : candidates.value()) {
            std::cout << c.L << ' ' << c.nx0 << ' ' << c.ny0 << ' ' << c.feasible << ' '
                      << equations(c, nz) << '\n';
            if (c.feasible && c.L >= 1 && c.nx0 * c.ny0 >= 16 * static_cast<std::size_t>(o.ranks))
                eligible.push_back(c);
        }
        std::sort(eligible.begin(), eligible.end(), [](auto a, auto b) { return a.L < b.L; });
        bool decreasing = eligible.size() >= 2;
        for (std::size_t i = 1; i < eligible.size(); ++i)
            decreasing = decreasing && equations(eligible[i - 1], nz) > equations(eligible[i], nz);
        if (decreasing)
            break;
        eligible.clear();
    }
    expect(eligible.size() >= 2, "no qualifying resolution; see all attempted candidate tables");
    const auto second = equations(eligible[1], nz);
    for (auto cap : {std::numeric_limits<std::size_t>::max(), second, second - 1, std::size_t{1}})
        check("coarse_cap_selection_matches_rule cap=" + std::to_string(cap), [&] {
            auto selected = std::find_if(eligible.begin(), eligible.end(), [&](const auto& c) {
                return equations(c, nz) <= cap;
            });
            const int rule = selected == eligible.end() ? 2 : 1;
            const auto& expected = rule == 2 ? eligible.back() : *selected;
            o.coarse_eq_cap = cap;
            const auto m = build(s, o);
            const auto& r = m.grid_report;
            std::cerr << "cap=" << cap << " expected L=" << expected.L << " rule=" << rule
                      << " N_L=" << equations(expected, nz) << "; actual L=" << r.levels - 1
                      << " rule=" << r.rule << " N_L=" << r.N_L << '\n';
            expect(r.levels == expected.L + 1 && r.rule == rule &&
                       r.N_L == equations(expected, nz) && r.auto_selected,
                   "automatic selection must honor coarse_eq_cap");
            expect(cap_warning(r.warnings) == (rule == 2), "cap warning only for rule 2");
            if (rule == 2)
                expect(std::any_of(r.warnings.begin(),
                                   r.warnings.end(),
                                   [&](const auto& w) {
                                       return w.find("coarse equations exceed n_cap") !=
                                                  std::string::npos &&
                                              w.ends_with("n_cap=" + std::to_string(cap));
                                   }),
                       "warning ends in exact cap");
        });
    check("coarse_cap_default_unchanged", [&] {
        expect(GridOptions{}.coarse_eq_cap == 50000, "default cap 50000");
        auto omitted = k1::options();
        omitted.nx = o.nx;
        omitted.ny = o.ny;
        omitted.cell_budget = o.cell_budget;
        auto explicit_default = omitted;
        explicit_default.coarse_eq_cap = 50000;
        same(build(s, omitted), build(s, explicit_default));
    });
    check("coarse_cap_ignored_for_explicit_levels", [&] {
        o.levels = 2;
        o.coarse_eq_cap = 1;
        auto a = build(s, o);
        o.coarse_eq_cap = 50000;
        auto b = build(s, o);
        same(a, b);
        expect(a.grid_report.rule == 0 && !a.grid_report.auto_selected &&
                   !cap_warning(a.grid_report.warnings),
               "explicit levels ignore positive caps");
    });
    for (int levels : {0, 2})
        check("coarse_cap_zero_rejected levels=" + std::to_string(levels), [&] {
            o.levels = levels;
            o.coarse_eq_cap = 0;
            auto m = build_tensor_grid(s, o);
            expect(!m, "zero coarse_eq_cap must be rejected");
            expect(m.error().path == "grid" && m.error().reason == "invalid options",
                   "zero cap uses existing invalid-options error");
        });
    check("coarse_cap_direct_rule3", [&] {
        StackModel tiny;
        tiny.id = "direct";
        tiny.outline.box = {0, 0, 1, 1};
        Layer layer;
        layer.name = "solid";
        layer.kind = "Explicit";
        layer.material = "organic";
        layer.thickness = 1;
        layer.n_elem_min = 1;
        tiny.layers = {layer};
        auto direct = k1::options();
        auto candidates = hierarchy_candidates(tiny, direct);
        expect(bool(candidates), "direct candidates");
        for (const auto& c : candidates.value())
            expect(!(c.feasible && c.L >= 1 && c.nx0 * c.ny0 >= 16),
                   "no eligible coarse candidate");
        direct.coarse_eq_cap = 1;
        auto a = build(tiny, direct);
        direct.coarse_eq_cap = std::numeric_limits<std::size_t>::max();
        auto b = build(tiny, direct);
        same(a, b);
        expect(a.grid_report.levels == 1 && a.grid_report.rule == 3 &&
                   a.grid_report.auto_selected && !cap_warning(a.grid_report.warnings),
               "direct selection independent of cap");
    });
}
#ifdef CHIPCAE_TEST_JSONCONS
std::string shell(const std::string& s) {
    std::string result = "'";
    for (char c : s)
        result += c == '\'' ? "'\\''" : std::string(1, c);
    return result + "'";
}
std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {(std::istreambuf_iterator<char>(in)), {}};
}
using Json = jsoncons::ojson;
std::vector<std::string> keys(const Json& j) {
    std::vector<std::string> result;
    for (const auto& field : j.object_range())
        result.emplace_back(field.key());
    return result;
}
struct Run {
    int code;
    std::string out, err;
    std::vector<Json> events;
};
void events(Run& r, bool success) {
    std::istringstream in(r.out);
    std::string line;
    int terminal = 0;
    while (std::getline(in, line)) {
        auto j = Json::parse(line);
        expect(j.is_object(), "every stdout line is a JSON event");
        const auto stage = j.at("stage").as<std::string>();
        if (stage == "success" || stage == "error")
            ++terminal;
        r.events.push_back(std::move(j));
    }
    expect(!r.events.empty() && terminal == 1, "exactly one terminal event");
    expect(r.events.back().at("stage").as<std::string>() == (success ? "success" : "error"),
           "expected terminal stage");
    if (success) {
        expect(r.events.size() == 4, "one rank-zero four-event sequence");
        const std::vector<std::string> stages = {"load", "mesh", "write", "success"};
        for (std::size_t i = 0; i < stages.size(); ++i)
            expect(r.events[i].at("stage").as<std::string>() == stages[i], "success event order");
    }
}
void preview(int argc, char** argv) {
    auto dir = fs::temp_directory_path() /
               ("chipcae-coarse-cap-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    expect(fs::create_directory(dir), "unique artifact directory");
    int invocation = 0;
    const bool mpi = argc == 4;
    auto invoke = [&](const std::string& extra, const fs::path& stem) {
        const auto id = std::to_string(invocation++);
        // Launcher flags follow the existing k1_preview_mpi_surface argument convention.
        std::string flags;
        if (mpi) {
            std::istringstream words(argv[3]);
            std::string word;
            while (words >> word)
                flags += " " + shell(word);
        }
        auto cmd = (mpi ? shell(argv[2]) + flags + " " : "") + shell(argv[1]) + " " +
                   shell(std::string(K1_ROOT) + "/schema/examples/fcbga_demo.stack.json") +
                   " --nx 4 --ny 4 --max-ratio 10 -o " + shell(stem.string()) + " " + extra + " >" +
                   shell((dir / (id + ".out")).string()) + " 2>" +
                   shell((dir / (id + ".err")).string());
        const int status = std::system(cmd.c_str());
        expect(status != -1 && WIFEXITED(status), "child exited normally");
        Run r{WEXITSTATUS(status), read(dir / (id + ".out")), read(dir / (id + ".err")), {}};
        std::cerr << "invocation " << id << " exit=" << r.code << '\n' << r.err;
        return r;
    };
    const auto before = failures;
    const auto output = dir / "same";
    Run baseline;
    if (!mpi)
        check("preview_default_no_cap_warning", [&] {
            baseline = invoke("", output);
            expect(baseline.code == 0, "default exit 0");
            events(baseline, true);
            expect(baseline.err.find("levels=auto(") != std::string::npos &&
                       baseline.err.find("coarse equations exceed n_cap") == std::string::npos,
                   "default auto levels without cap warning");
        });
    check(mpi ? "preview_cap_one_mpi" : "preview_cap_one_forces_rule2", [&] {
        auto r = invoke("--coarse-eq-cap 1", dir / "one");
        expect(r.code == 0, "--coarse-eq-cap 1 must be accepted (exit 0)");
        events(r, true);
        expect(r.err.find("rule=2") != std::string::npos, "cap 1 forces rule 2");
        std::istringstream lines(r.err);
        std::string line;
        bool warning = false;
        while (std::getline(lines, line))
            warning = warning || (line.starts_with("warning: ") &&
                                  line.find("coarse equations exceed n_cap") != std::string::npos &&
                                  line.ends_with("n_cap=1"));
        expect(warning, "warning line ends in n_cap=1");
        if (!mpi) {
            expect(!baseline.events.empty(), "default success available for key comparison");
            expect(keys(r.events.back()) == keys(baseline.events.back()),
                   "success key order unchanged");
            expect(keys(Json::parse(r.events.back().at("message").as<std::string>())) ==
                       keys(Json::parse(baseline.events.back().at("message").as<std::string>())),
                   "success.message key order unchanged");
        }
    });
    if (!mpi) {
        check("preview_cap_default_value_identical", [&] {
            auto r = invoke("--coarse-eq-cap 50000", output);
            expect(r.code == 0, "explicit default exit 0");
            events(r, true);
            expect(r.out == baseline.out, "default stdout identical bytes at same output path");
        });
        std::vector<std::pair<std::string, std::string>> invalid;
        for (const auto& v : {"0", "-3", "abc", "1.5", "2147483648"})
            invalid.emplace_back("--coarse-eq-cap " + shell(v),
                                 std::string("invalid integer: ") + v);
        invalid.emplace_back("--coarse-eq-cap 5 --coarse-eq-cap 6",
                             "duplicate option: --coarse-eq-cap");
        invalid.emplace_back("--coarse-eq-cap", "missing value for --coarse-eq-cap");
        invalid.emplace_back("--coarse-eq-cap ''", "missing value for --coarse-eq-cap");
        invalid.emplace_back("--Coarse-Eq-Cap 1", "unexpected argument: --Coarse-Eq-Cap");
        for (const auto& [args, message] : invalid)
            check("preview_cap_invalid_values " + args, [&] {
                auto stem = dir / ("bad-" + std::to_string(invocation));
                auto r = invoke(args, stem);
                expect(r.code == 1, "invalid option exit exactly 1");
                events(r, false);
                expect(!fs::exists(stem.string() + ".vtkhdf") &&
                           !fs::exists(stem.string() + ".eb.vtkhdf"),
                       "neither failed output exists");
                expect(r.events.back().at("message").as<std::string>().find(message) !=
                           std::string::npos,
                       message.c_str());
            });
    }
    if (failures == before)
        fs::remove_all(dir);
    else
        std::cerr << "Preview artifacts retained: " << dir << '\n';
}
#endif
} // namespace
int main(int argc, char** argv) {
    const auto start = std::chrono::steady_clock::now();
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    try {
        expect(argc == 1 || argc == 2 || argc == 4, "library or preview launcher arguments");
        if (argc == 1)
            library();
#ifdef CHIPCAE_TEST_JSONCONS
        else
            preview(argc, argv);
#else
        else {
            (void)argv;
            throw std::runtime_error("preview tests require HDF5 and JSONCONS");
        }
#endif
    } catch (const std::exception& e) {
        std::cerr << "FAIL setup: " << e.what() << '\n';
        ++failures;
    }
    rusage self{}, children{};
    if (getrusage(RUSAGE_SELF, &self) == 0 && getrusage(RUSAGE_CHILDREN, &children) == 0) {
        // ru_maxrss is bytes on macOS and KiB on Linux. This is the maximum
        // individual process RSS, not a sum of simultaneous processes.
        auto peak = std::max(self.ru_maxrss, children.ru_maxrss);
#ifdef __APPLE__
        peak /= 1024;
#endif
        std::cout << "Measured wall_s="
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                  << " maxrss_KiB=" << peak << '\n';
    }
    return failures == 0 ? 0 : 1;
}
