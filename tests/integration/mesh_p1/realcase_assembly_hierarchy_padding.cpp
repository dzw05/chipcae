#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif
#include "support.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sys/resource.h>
#ifdef CHIPCAE_TEST_JSONCONS
#include <jsoncons/json.hpp>
#include <sys/wait.h>
#endif

namespace {
using namespace chipcae::mesh;
using k1::expect;
namespace fs = std::filesystem;

constexpr char rejection[] = "HIERARCHY_INVALID: hierarchy padding violates budget or max_ratio";

void close(double actual, double expected) {
    expect(std::isfinite(actual) &&
               std::abs(actual - expected) <= 1e-10 + 5.5e-6 * std::abs(expected),
           "floating comparison: abs <= 1e-10 + 5.5e-6 * abs(expected)");
}

StackModel stack(int nz) {
    StackModel s;
    s.id = "synthetic-hierarchy-boundary";
    s.outline.box = {0, 0, 20, 10};
    Layer layer;
    layer.name = "solid";
    layer.kind = "Explicit";
    layer.material = "organic";
    layer.thickness = 1;
    layer.grading = 1;
    layer.n_elem_min = nz;
    layer.regions.push_back({"feature", "silicon", "feature", {{0, 0, 1, 1}, {}}});
    s.layers = {layer};
    return s;
}

GridOptions options() {
    GridOptions o;
    o.nx = o.ny = 4;
    o.levels = 0;
    o.max_ratio = 100;
    expect(o.cell_budget == 50000 && o.coarse_eq_cap == 50000 && o.ranks == 1 && o.kz_min == 1,
           "default budget, coarse equation cap, ranks and kz_min");
    // Normalize to keep the specified comparison meaningful for this tiny default.
    close(o.snap_tol / 1e-14, 1);
    return o;
}

void row(const LevelCandidate& actual, const LevelCandidate& expected) {
    expect(actual.L == expected.L && actual.nx0 == expected.nx0 && actual.ny0 == expected.ny0 &&
               actual.padded_cells == expected.padded_cells && actual.feasible == expected.feasible,
           "exact candidate L/nx0/ny0/axis-padding/feasibility");
}

void uniform(const std::vector<chipcae::Real>& axis, double end, double spacing) {
    expect(axis.size() >= 2, "axis has cells");
    close(axis.front(), 0);
    close(axis.back(), end);
    for (std::size_t i = 1; i < axis.size(); ++i) {
        const auto width = axis[i] - axis[i - 1];
        expect(width > 0, "positive cell width");
        close(width, spacing);
        if (i > 1)
            close(width / (axis[i - 1] - axis[i - 2]), 1);
    }
}

// Hand-derived oracle, recorded before execution (no production padding/selection copy):
// feature x=[0,1,20], y=[0,1,10]; 1/4 spacing gives x=[4,76], y=[4,36].
// Expanded xy=80*40=3200. The largest feasible integer nz is 50000/3200=15;
// this is a 48000-cell boundary control, not an exactly 50000-cell fixture.
// nz=16: requested 4*4*16=256; expanded 51200. L=0 adds no cells and axis
// ratios are 1, but 80 > 50000/40/16=78: the final dense budget check rejects.
// nz=15: requested 240; expanded 48000. Coarse equations at L=1,2,3 are
// 3*(81*41*31)=308853, 3*(41*21*31)=80073, 3*(21*11*31)=21483.
// L=3 has 10*5=50 columns >=16 and is the first coarse equation count <=50000.
// L>=4 cannot fit: even L=4 needs at least 80*48*15=57600 cells.
// Removing the expanded-grid budget check or changing selection to accept the
// first coarse candidate would break these assertions.
void memory(int nz) {
    const auto s = stack(nz);
    const auto o = options();
    auto candidates = hierarchy_candidates(s, o);
    if (!candidates)
        throw std::runtime_error(candidates.error().path + ": " + candidates.error().reason);
    const auto& rows = candidates.value();
    expect(rows.size() == 31, "exactly 31 candidate rows");
    for (std::size_t i = 0; i < rows.size(); ++i)
        expect(rows[i].L == static_cast<int>(i), "candidate order L=0 through L=30");
    const auto choice = select_levels(rows, static_cast<std::size_t>(nz), o.ranks, o.coarse_eq_cap);
    if (nz == 16) {
        row(rows[0], {0, 80, 40, 0, false});
        expect(std::none_of(rows.begin(), rows.end(), [](const auto& c) { return c.feasible; }),
               "nz=16 has no feasible candidate");
        expect(choice.L == 0 && choice.rule == 3 && choice.C_L == 0 && choice.N_L == 0,
               "rule 3 default fallback; zero metrics are unmeasured, not direct-grid counts");
        expect(4 * 4 * nz == 256 && 80 * 40 * nz == 51200 && 50000 / 40 / nz == 78 &&
                   80 > 50000 / 40 / nz,
               "requested grid fits; expanded grid exceeds budget with zero L=0 padding");
        // Segment widths are 1/4, 19/76 and 9/36, independently of prepare().
        close((19.0 / 76) / (1.0 / 4), 1);
        close((9.0 / 36) / (1.0 / 4), 1);
        auto result = build_tensor_grid(s, o);
        expect(!result, "nz=16 must reject rather than allocate an over-budget direct grid");
        expect(result.error().path == "HIERARCHY_INVALID" &&
                   result.error().reason == "hierarchy padding violates budget or max_ratio",
               "exact final hierarchy error, not an earlier request/grading/interface error");
        std::cout << "nz=16 requested=256 expanded=51200 padding=0; " << rejection << '\n';
        return;
    }
    const std::array<LevelCandidate, 4> expected{
        {{0, 80, 40, 0, true}, {1, 40, 20, 0, true}, {2, 20, 10, 0, true}, {3, 10, 5, 0, true}}};
    for (std::size_t i = 0; i < expected.size(); ++i)
        row(rows[i], expected[i]);
    for (std::size_t i = 4; i < rows.size(); ++i)
        expect(!rows[i].feasible, "nz=15 L>=4 infeasible");
    const std::array<std::size_t, 3> equations{308853, 80073, 21483};
    for (std::size_t i = 1; i <= equations.size(); ++i)
        expect(3 * (2 * rows[i].nx0 + 1) * (2 * rows[i].ny0 + 1) * (2 * nz + 1) == equations[i - 1],
               "hand-derived coarse equation counts");
    expect(choice.L == 3 && choice.rule == 1 && choice.C_L == 50 && choice.N_L == 21483,
           "first eligible coarse candidate below equation cap");
    expect(4 * 4 * nz == 240 && 80 * 40 * nz == 48000 && 50000 / (80 * 40) == nz,
           "nz=15 is largest feasible integer z count");
    auto result = build_tensor_grid(s, o);
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    const auto& m = result.value();
    expect(m.axes[0].size() == 81 && m.axes[1].size() == 41 && m.axes[2].size() == 16,
           "expanded axis lengths 81/41/16");
    expect(m.hex.size() == 8 * 48000 && m.elem_gid.size() == 48000 && m.node_gid.size() == 53136,
           "48000 solid hexes and 53136 nodes");
    const auto& r = m.grid_report;
    expect(r.void_cells == 0 && r.padding == std::array<std::size_t, 2>{0, 0},
           "zero void cells and zero axis padding");
    expect(r.levels == 4 && r.level_axes.size() == 4 && r.auto_selected && r.rule == 1 &&
               r.N_L == 21483,
           "four hierarchy levels, automatic rule 1, 21483 equations");
    expect(r.level_axes.front()[0].size() == 11 && r.level_axes.front()[1].size() == 6,
           "10 by 5 coarse columns");
    uniform(m.axes[0], 20, .25);
    uniform(m.axes[1], 10, .25);
    uniform(m.axes[2], 1, 1.0 / 15);
    std::cout << "nz=15 requested=240 expanded=48000 padding=0 rule=1 L=3 N_L=21483\n";
}

#ifdef CHIPCAE_TEST_JSONCONS
using Json = jsoncons::ojson;
std::string shell(const std::string& value) {
    std::string out = "'";
    for (char c : value)
        out += c == '\'' ? "'\\''" : std::string(1, c);
    return out + "'";
}
std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    expect(bool(in), "open captured stream");
    return {std::istreambuf_iterator<char>(in), {}};
}
struct Temporary {
    fs::path path = fs::current_path() /
                    ("hierarchy boundary ' " +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temporary() { expect(fs::create_directory(path), "create isolated build temporary directory"); }
    ~Temporary() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};
void preview(const fs::path& executable, int nz) {
    expect(fs::is_regular_file(executable), "required real preview executable exists");
    Temporary temp;
    {
        std::ofstream out(temp.path / "stack.json");
        out << R"({"id":"synthetic-hierarchy-boundary","unit":"m",
"outline":{"box":[0,0,20,10]},"symmetry":"none","package_type":"FCBGA",
"layers":[{"name":"solid","kind":"Explicit","material":"organic","thickness":1,
"grading":1,"n_elem_min":)"
            << nz << R"(,"regions":[{"name":"feature","material":"silicon","body":"feature",
"footprint":{"box":[0,0,1,1]}}]}],"activation_groups":[]})";
        out.close();
        expect(bool(out), "write valid self-contained stack-0.2 input");
    }
    // exec replaces the shell so WIFEXITED also distinguishes preview signals.
    const auto command = "cd " + shell(temp.path.string()) + " && exec " +
                         shell(executable.string()) +
                         " stack.json -o preview --nx 4 --ny 4 --levels 0 --max-ratio 100"
                         " >stdout 2>stderr";
    const int status = std::system(command.c_str());
    expect(status != -1, "preview process launched");
    const auto out = read(temp.path / "stdout"), err = read(temp.path / "stderr");
    std::cout << "preview nz=" << nz << " raw_status=" << status << "\nstdout:\n"
              << out << "stderr:\n"
              << err;
    expect(WIFEXITED(status), "preview terminated normally, not by signal");
    expect(WEXITSTATUS(status) == (nz == 16 ? 4 : 0), "preview exact exit: nz=16 -> 4; nz=15 -> 0");
    expect(!out.empty() && out.back() == '\n', "complete LF-terminated JSON event stream");
    std::vector<Json> events;
    std::istringstream lines(out);
    std::string line;
    while (std::getline(lines, line))
        events.push_back(Json::parse(line));
    const std::vector<std::string> stages =
        nz == 16 ? std::vector<std::string>{"load", "mesh", "error"}
                 : std::vector<std::string>{"load", "mesh", "write", "success"};
    expect(events.size() == stages.size(), "exact event count; no extra success after error");
    for (std::size_t i = 0; i < stages.size(); ++i)
        expect(events[i].at("stage").as<std::string>() == stages[i], "exact event order");
    if (nz == 16) {
        expect(events.back().at("message").as<std::string>() == rejection,
               "exact error event message");
        std::istringstream diagnostics(err);
        bool found = false;
        while (std::getline(diagnostics, line))
            found = found || line == rejection;
        expect(found, "stderr contains the complete exact hierarchy error line");
    } else {
        const auto& success = events.back();
        for (const auto& [key, value] :
             std::array<std::pair<const char*, int>, 8>{{{"nx0", 10},
                                                         {"ny0", 5},
                                                         {"nz", 15},
                                                         {"cell_count", 48000},
                                                         {"node_count", 53136},
                                                         {"padded_cells", 0},
                                                         {"void_cells", 0},
                                                         {"cell_budget", 50000}}}) {
            expect(success.at(key).as<int>() == value, key);
            expect(Json::parse(success.at("message").as<std::string>()).at(key).as<int>() == value,
                   "success.message agrees with structured event fields");
        }
        // The CLI digest exposes the maximum level index, report.levels - 1.
        // The memory assertions above independently require four hierarchy levels.
        const auto level = success.at("L").as<int>();
        if (level != 3)
            throw std::runtime_error("success.L must be maximum level index 3; actual=" +
                                     std::to_string(level));
        expect(Json::parse(success.at("message").as<std::string>()).at("L").as<int>() == 3,
               "success.message.L must also be maximum level index 3");
    }
}
#endif
} // namespace

int main(int argc, char** argv) {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    const auto start = std::chrono::steady_clock::now();
    int failures = 0;
    auto check = [&](const std::string& name, auto test) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    };
    for (int nz : {16, 15})
        check("memory nz=" + std::to_string(nz), [&] { memory(nz); });
#ifdef CHIPCAE_TEST_JSONCONS
    check("required CLI argument",
          [&] { expect(argc == 2, "HDF5+JSONCONS requires preview argument"); });
    if (argc == 2)
        for (int nz : {16, 15})
            check("preview nz=" + std::to_string(nz), [&] { preview(fs::absolute(argv[1]), nz); });
#else
    (void)argv;
    check("memory configuration",
          [&] { expect(argc == 1, "reduced build runs both memory cases"); });
#endif
    rusage self{}, children{};
    if (getrusage(RUSAGE_SELF, &self) == 0 && getrusage(RUSAGE_CHILDREN, &children) == 0) {
        auto peak = std::max(self.ru_maxrss, children.ru_maxrss);
#ifdef __APPLE__
        peak /= 1024;
#endif
        std::cout << "runtime_s="
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                  << " peak_RSS_KiB=" << peak << '\n';
        check("RSS limit", [&] { expect(peak <= 2048L * 1024, "peak RSS <=2048 MiB"); });
    }
    return failures == 0 ? 0 : 1;
}

// Sanitized diagnostic conclusions (synthetic fixtures; no production changes):
// The revised CLI acceptance preserves success.L=3 as the maximum level index;
// the independent memory report still requires four hierarchy levels.
// The unchanged assembly CTest remains FAILED: import exits 0, preview exits 4
// with the same hierarchy error. This expected red result is diagnostic evidence.
// Serial adjacent snapshots establish the export boundary at 145c8860 -> 63d6e882:
// the parent preview succeeds, the child rejects. Board subdivisions change from
// [1,1,1] to [1,23,1]; the assembly appends two layers once, giving nz=5 -> 27.
// All five snapshot runs agree with one common preview consuming unchanged
// exports: two before the boundary succeed, three after it reject. Public API
// enumeration returns 31 rows; every post-boundary candidate is infeasible.
// The core count is inherited once, not duplicated by assembly splitting.
// Feature expansion requires 80*40 columns: minimum dense cells rise from 16000
// to 86400, exceeding the unchanged 50000 budget by 36400. Requested 4*4*27=432
// fits. At fallback L=0 no padding is needed and xy width ratios are 1; the final
// check rejects because 80 > 50000/40/27=46. No over-budget success is justified.
// Rule-3 C_L=N_L=0 are defaults; rejected builds produce no measured grid report.
// The imported board's adjacent dz ratio is <=2, while the added assembly
// interface is 200/35 <100, so neither preliminary grading check is the cause.
// Next card, INT/M1: align requested/preflight and feature-expanded counts.
// Priority proposal A: evaluate symmetric grading inside the thick core. Eight
// core cells plus two copper cells give nz=10. Refining the added 200 and 300 um
// regions into two cells each also bounds their adjacent ratios by 2: nz=14,
// dense=44800, headroom=5200. These are calculated proposals, not modified inputs.
// Current grading encodes one directed geometric sequence per layer. A compatible
// core example needs two equal-thickness halves, four cells each, with grading q
// and 1/q, q about 1.76859570747517. Logical splitting, stable references and golden
// migrations require architecture approval; no existing golden is changed here.
// Proposal B: keep subdivisions and explicitly provision at least 86400 cells;
// L=3 then has C_L=50, N_L=38115 with the coarse cap still 50000. This changes the
// request, not exporter goldens. No changed-budget run is claimed by this card.
// M1 owns uniform_layer_counts/to_stack_impl and merge_parts representation work;
// INT owns preview/case budget alignment. No legal rejected candidate establishes
// an M2 meshing defect. Allocation and diagnostic-contract changes need review.
