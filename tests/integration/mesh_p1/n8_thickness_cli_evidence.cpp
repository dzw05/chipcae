#include "chipcae/mesh/background/thickness_levels.hpp"

#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <hdf5.h>
#include <iostream>
#include <iterator>
#include <jsoncons/json.hpp>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace chipcae::mesh;
using chipcae::Index;
using chipcae::Real;
using Json = jsoncons::ojson;
using Axes = std::array<std::vector<Real>, 3>;
// Hand calculation: 4*4*(2+4), 4*4*(4+8), 4*4*(8+16).
const std::array<std::vector<Local>, 3> divisions{{{2, 4}, {4, 8}, {8, 16}}};
constexpr std::array<Index, 3> counts{96, 192, 384};
constexpr std::array<std::size_t, 3> nodes{175, 325, 625};
constexpr std::array<std::size_t, 3> z_nodes{7, 13, 25};
const std::vector<Real> xy{0, .001, .002, .003, .004};
constexpr Real total_thickness = .003;
const std::string budget_error =
    "cell_budget: requested xyz resolution exceeds budget; revise nx/ny/n_elem_min explicitly";

void check(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}
template <class T>
T value(Expected<T> result, const std::string& label) {
    if (!result)
        throw std::runtime_error(label + ": " + result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}
void near(Real actual, Real expected, Real tolerance, const std::string& label) {
    check(std::isfinite(actual) && std::abs(actual - expected) <= tolerance, label);
}
struct Temporary {
    fs::path path = fs::temp_directory_path() /
                    ("chipcae-n8-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temporary() { check(fs::create_directory(path), "create unique temporary directory"); }
    ~Temporary() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};
std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    check(bool(input), "read " + path.filename().string());
    return {std::istreambuf_iterator<char>(input), {}};
}
void write(const fs::path& path, const Json& document) {
    std::ofstream output(path);
    output << document << '\n';
    output.close();
    check(bool(output), "write synthetic stack");
}
std::string quote(const std::string& text) {
    std::string result = "'";
    for (const auto c : text)
        result += c == '\'' ? "'\\''" : std::string(1, c);
    return result + "'";
}
struct Run {
    fs::path directory;
    int status;
    std::string output, diagnostic, events;
    std::vector<Json> lines;

    Json terminal(int code, const std::string& stage) const {
        check(status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == code,
              "expected exit " + std::to_string(code) + ", system status " +
                  std::to_string(status) + "\nstdout:\n" + output + "stderr:\n" + diagnostic);
        check(output == events, "stdout and events JSONL are byte identical");
        check(!lines.empty() && lines.back().at("stage").as<std::string>() == stage,
              "last event is " + stage);
        int terminals = 0;
        for (const auto& line : lines) {
            const auto current = line.at("stage").as<std::string>();
            check(current != (stage == "success" ? "error" : "success"),
                  "no opposite terminal event");
            if (current == stage)
                ++terminals;
        }
        check(terminals == 1, "exactly one terminal " + stage);
        return lines.back();
    }
    void error(int code, const std::string& message, bool coarse_diagnostics = false) const {
        const auto event = terminal(code, "error");
        const auto actual = event.at("message").as<std::string>();
        check(actual == message, "expected error '" + message + "', got '" + actual + "'");
        const auto error_line = message + "\n";
        check(diagnostic == error_line || diagnostic.ends_with("\n" + error_line),
              "stderr ends with exact error line plus LF: " + diagnostic);
        if (!coarse_diagnostics)
            check(diagnostic == error_line, "stderr is exact error text plus LF: " + diagnostic);
    }
};
Run invoke(const fs::path& executable,
           const fs::path& directory,
           const fs::path& input,
           Index budget,
           const std::string& extra) {
    check(fs::create_directory(directory), "each CLI call uses a new empty directory");
    const auto command = "cd " + quote(directory.string()) + " && " + quote(executable.string()) +
                         " " + quote(input.string()) + " --nx 4 --ny 4 --levels 1 --cell-budget " +
                         std::to_string(budget) + " -o grid --events-file events.jsonl " + extra +
                         " >stdout 2>stderr";
    const auto status = std::system(command.c_str());
    Run run{directory,
            status,
            read(directory / "stdout"),
            read(directory / "stderr"),
            read(directory / "events.jsonl"),
            {}};
    check(!run.output.empty() && run.output.back() == '\n', "LF-terminated JSONL stdout");
    std::size_t begin = 0;
    while (begin < run.output.size()) {
        const auto end = run.output.find('\n', begin);
        run.lines.push_back(Json::parse(run.output.substr(begin, end - begin)));
        begin = end + 1;
    }
    return run;
}
void files(const Run& run, std::vector<std::string> expected) {
    std::vector<std::string> actual;
    for (const auto& entry : fs::recursive_directory_iterator(run.directory))
        if (entry.path().extension() == ".vtkhdf")
            actual.push_back(entry.path().filename().string());
    std::sort(actual.begin(), actual.end());
    std::sort(expected.begin(), expected.end());
    check(actual == expected, "exact VTKHDF output set");
}
struct H5Handle {
    hid_t id;
    herr_t (*close)(hid_t);
    H5Handle(hid_t handle, herr_t (*closer)(hid_t)) : id(handle), close(closer) {
        check(id >= 0, "open HDF5 handle");
    }
    H5Handle(const H5Handle&) = delete;
    H5Handle& operator=(const H5Handle&) = delete;
    ~H5Handle() { close(id); }
};
struct Grid {
    Axes axes;
    Index cells = 0;
    std::size_t points = 0;
};
Grid grid(const fs::path& path, std::size_t expected_points) {
    H5Handle file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    H5Handle points(H5Dopen2(file.id, "/VTKHDF/Points", H5P_DEFAULT), H5Dclose);
    H5Handle space(H5Dget_space(points.id), H5Sclose);
    check(H5Sget_simple_extent_ndims(space.id) == 2, "Points has rank two");
    hsize_t dimensions[2]{};
    check(H5Sget_simple_extent_dims(space.id, dimensions, nullptr) == 2 &&
              dimensions[0] == expected_points && dimensions[1] == 3,
          "Points shape is the hand-calculated node count by three");
    std::vector<Real> coordinates(expected_points * 3);
    check(H5Dread(
              points.id, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, coordinates.data()) >= 0,
          "read Points");
    Grid result;
    result.points = expected_points;
    for (std::size_t p = 0; p < expected_points; ++p)
        for (std::size_t a = 0; a < 3; ++a) {
            const auto coordinate = coordinates[3 * p + a];
            check(std::isfinite(coordinate), "all point coordinates finite");
            result.axes[a].push_back(coordinate);
        }
    for (auto& axis : result.axes) {
        std::sort(axis.begin(), axis.end());
        axis.erase(std::unique(axis.begin(), axis.end()), axis.end());
    }
    H5Handle cells(H5Dopen2(file.id, "/VTKHDF/NumberOfCells", H5P_DEFAULT), H5Dclose);
    H5Handle cell_space(H5Dget_space(cells.id), H5Sclose);
    hsize_t cell_dimension = 0;
    check(H5Sget_simple_extent_ndims(cell_space.id) == 1 &&
              H5Sget_simple_extent_dims(cell_space.id, &cell_dimension, nullptr) == 1 &&
              cell_dimension == 1,
          "NumberOfCells shape is [1]");
    std::int64_t cell_count = 0;
    check(H5Dread(cells.id, H5T_NATIVE_INT64, H5S_ALL, H5S_ALL, H5P_DEFAULT, &cell_count) >= 0,
          "read NumberOfCells");
    result.cells = cell_count;
    return result;
}
void eb(const fs::path& path) {
    check(fs::is_regular_file(path), "EB companion exists");
    H5Handle file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
}
GridOptions options(Index budget = 192) {
    GridOptions result;
    result.nx = result.ny = 4;
    result.levels = 1;
    result.cell_budget = budget;
    check(result.kz_min == 1, "GridOptions kz_min retains its independent default");
    return result;
}
void report(const ThicknessLevelReport& r, std::size_t level) {
    check(r.level == static_cast<int>(level) && r.kz == divisions[level], "report level and kz");
    check(r.cells == counts[level] && r.dense_cells == counts[level] &&
              r.cell_budget == counts[level],
          "report retained cells, dense cells and exact boundary budget");
    check(r.void_cells == 0 && r.grid_levels == 1, "no void cells and pinned grid levels");
}
std::array<Axes, 3> library(const StackModel& stack) {
    const auto plan = value(plan_thickness_levels(stack, options(), 2), "plan");
    check(plan.kz == divisions && plan.cell_budget == counts, "hand-calculated plan and budgets");
    check(plan.levels == 1 && plan.grading_unity, "fixed L=0 and unity grading");
    std::array<Axes, 3> axes;
    std::array<std::vector<std::array<std::vector<Real>, 2>>, 3> level_axes;
    std::vector<int> order;
    const auto result = value(
        for_each_thickness_level(
            stack,
            options(),
            2,
            [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                check(r.level >= 0 && r.level < 3, "visitor level range");
                const auto i = static_cast<std::size_t>(r.level);
                order.push_back(r.level);
                report(r, i);
                check(mesh.vertices.size() == 3 * nodes[i] &&
                          mesh.hex.size() == 8 * static_cast<std::size_t>(counts[i]),
                      "visitor mesh node and connectivity counts");
                check(mesh.grid_report.padding == std::array<std::size_t, 2>{0, 0}, "no padding");
                axes[i] = mesh.axes;
                level_axes[i] = mesh.grid_report.level_axes;
                return true;
            }),
        "visit sequence");
    check(order == std::vector<int>{0, 2, 1}, "visitor execution order is 0,2,1");
    for (std::size_t i = 0; i < 3; ++i) {
        report(result.levels[i], i);
        check(axes[i][0] == xy && axes[i][1] == xy, "visitor exact analytic X/Y axes");
        check(level_axes[i] == level_axes[1] && level_axes[i].size() == 1,
              "identical pinned hierarchy axes across thickness levels");
        check(level_axes[i][0][0] == xy && level_axes[i][0][1] == xy,
              "hierarchy level axes match fixed X/Y");
    }
    // Exact binary rational 672/192 = 7/2 is required by the acceptance contract.
    check(result.total_cells == 672 && result.cost_ratio == 3.5, "total cells 672, cost ratio 3.5");
    return axes;
}
void z_geometry(const std::array<Grid, 3>& grids) {
    constexpr std::array<std::array<std::size_t, 3>, 3> interfaces{
        {{0, 2, 6}, {0, 4, 12}, {0, 8, 24}}};
    constexpr std::array<Real, 3> boundary{0, .001, .003};
    constexpr std::array<Real, 2> thickness{.001, .002};
    for (std::size_t i = 0; i < 3; ++i) {
        const auto& z = grids[i].axes[2];
        check(z.size() == z_nodes[i], "exact Z node count 7/13/25");
        for (std::size_t k = 1; k < z.size(); ++k)
            check(z[k] > z[k - 1], "strictly increasing Z");
        for (std::size_t l = 0; l < 3; ++l) {
            near(z[interfaces[i][l]], boundary[l], 1e-14 * total_thickness, "analytic interface");
            check(z[interfaces[i][l]] == grids[1].axes[2][interfaces[1][l]],
                  "interfaces exactly equal across all three grids");
        }
        for (std::size_t l = 0; l < 2; ++l) {
            const auto n = static_cast<std::size_t>(divisions[i][l]);
            for (std::size_t j = 0; j <= n; ++j)
                near(z[interfaces[i][l] + j],
                     boundary[l] + static_cast<Real>(j) * thickness[l] / static_cast<Real>(n),
                     1e-13 * total_thickness,
                     "analytic a+j*t/n node, relative tolerance zero");
        }
    }
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& coarse = grids[i].axes[2];
        const auto& fine = grids[i + 1].axes[2];
        check(fine.size() > coarse.size(), "strict proper nesting increases node count");
        for (std::size_t k = 0; k < coarse.size(); ++k) {
            near(fine[2 * k], coarse[k], 1e-13 * total_thickness, "old nodes occupy even indices");
            if (k + 1 < coarse.size()) {
                near(fine[2 * k + 1],
                     (coarse[k] + coarse[k + 1]) / 2,
                     1e-13 * total_thickness,
                     "new nodes are interval midpoints");
                check(fine[2 * k + 1] > coarse[k] && fine[2 * k + 1] < coarse[k + 1],
                      "new midpoint strictly inside old interval");
            }
        }
    }
    check(2 * grids[0].cells == grids[1].cells && 2 * grids[1].cells == grids[2].cells,
          "retained cells exactly 1:2:4");
}
void summary(const Json& event) {
    const auto message = Json::parse(event.at("message").as<std::string>());
    for (const auto* object : {&event, &message}) {
        check(object->at("thickness_levels") == Json::parse("[[2,4],[4,8],[8,16]]"),
              "top-level and message thickness arrays");
        check(object->at("cost_ratio").is_number() && object->at("cost_ratio").as<Real>() == 3.5,
              "top-level and message numeric cost ratio exactly 3.5");
        for (const auto& [key, expected] :
             std::vector<std::pair<std::string, int>>{{"L", 0},
                                                      {"nx0", 4},
                                                      {"ny0", 4},
                                                      {"nz", 12},
                                                      {"cell_count", 192},
                                                      {"node_count", 325},
                                                      {"padded_cells", 0},
                                                      {"void_cells", 0},
                                                      {"cell_budget", 192}})
            check(object->at(key).as<int>() == expected, "production summary " + key);
        check(object->at("min_elems_per_layer").is_null(), "no CLI layer minimum override");
    }
}
void budget_boundary(const StackModel& stack) {
    const auto plan = value(plan_thickness_levels(stack, options(191), 2), "B=191 plan");
    check(plan.cell_budget == std::array<Index, 3>{96, 191, 382}, "B=191 exact budgets");
    std::vector<int> visited;
    const auto result = for_each_thickness_level(
        stack,
        options(191),
        2,
        [&](const ThicknessLevelReport& r, HexMeshArrays&) -> Expected<bool> {
            visited.push_back(r.level);
            check(r.level == 0 && r.cell_budget == 96 && r.cells == 96 && r.dense_cells == 96 &&
                      r.void_cells == 0,
                  "B=191 coarse level passes at exact budget");
            return true;
        });
    check(!result, "B=191 fails when fine level needs 384 cells");
    check(visited == std::vector<int>{0}, "only coarse visitor reached before budget failure");
    check(result.error().path + ": " + result.error().reason == budget_error,
          "library exact xyz budget error");
}
} // namespace

int main(int argc, char** argv) {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    try {
        check(argc == 2, "one preview executable argument");
        Temporary temporary;
        const auto executable = fs::absolute(argv[1]);
        auto production = Json::parse(R"({"id":"synthetic_n8","unit":"m","symmetry":"none",
            "package_type":"test","outline":{"box":[0,0,0.004,0.004]},
            "layers":[{"name":"base","kind":"Explicit","material":"organic",
            "thickness":0.001,"n_elem_min":4,"grading":1},
            {"name":"top","kind":"Explicit","material":"organic",
            "thickness":0.002,"n_elem_min":8,"grading":1}]})");
        std::array<fs::path, 3> inputs;
        std::array<StackModel, 3> stacks;
        for (std::size_t i = 0; i < 3; ++i) {
            auto document = production;
            for (std::size_t l = 0; l < 2; ++l)
                document["layers"][l]["n_elem_min"] = divisions[i][l];
            inputs[i] = temporary.path / ("lv" + std::to_string(i) + ".stack.json");
            write(inputs[i], document);
            stacks[i] =
                value(load_stack(inputs[i], fs::path(K1_ROOT) / "schema/stack-0.2.schema.json"),
                      "load independent synthetic stack");
            auto normalized = Json::parse(read(inputs[i]));
            for (std::size_t l = 0; l < 2; ++l) {
                check(stacks[i].layers[l].n_elem_min == divisions[i][l],
                      "independent input divisions");
                normalized["layers"][l]["n_elem_min"] = divisions[1][l];
            }
            check(normalized == production, "three serialized inputs differ only in n_elem_min");
        }
        const auto axes = library(stacks[1]);
        std::cout << "PASS independent inputs and library plan/visitor\n";
        const auto sequence =
            invoke(executable, temporary.path / "sequence", inputs[1], 192, "--thickness-levels 2");
        summary(sequence.terminal(0, "success"));
        files(sequence,
              {"grid-lv0.vtkhdf",
               "grid-lv0.eb.vtkhdf",
               "grid.vtkhdf",
               "grid.eb.vtkhdf",
               "grid-lv2.vtkhdf",
               "grid-lv2.eb.vtkhdf"});
        std::array<Grid, 3> grids;
        constexpr std::array<const char*, 3> stems{"grid-lv0", "grid", "grid-lv2"};
        for (std::size_t i = 0; i < 3; ++i) {
            const auto stem = std::string(stems[i]);
            grids[i] = grid(sequence.directory / (stem + ".vtkhdf"), nodes[i]);
            eb(sequence.directory / (stem + ".eb.vtkhdf"));
            check(grids[i].cells == counts[i], "sequence NumberOfCells hits boundary budget");
            check(grids[i].axes == axes[i], "serialized sequence axes exactly equal library axes");
            check(grids[i].axes[0] == xy && grids[i].axes[1] == xy, "serialized analytic X/Y axes");
            const auto replay = invoke(executable,
                                       temporary.path / ("replay-" + std::to_string(i)),
                                       inputs[i],
                                       counts[i],
                                       "");
            const auto replay_event = replay.terminal(0, "success");
            check(replay_event.at("cell_budget").as<Index>() == counts[i] &&
                      replay_event.at("cell_count").as<Index>() == counts[i] &&
                      replay_event.at("node_count").as<std::size_t>() == nodes[i],
                  "independent replay exact counts and budget");
            files(replay, {"grid.vtkhdf", "grid.eb.vtkhdf"});
            const auto replay_grid = grid(replay.directory / "grid.vtkhdf", nodes[i]);
            eb(replay.directory / "grid.eb.vtkhdf");
            check(replay_grid.cells == counts[i] && replay_grid.axes == grids[i].axes,
                  "independent replay and sequence counts/axes exactly agree");
        }
        z_geometry(grids);
        std::cout << "PASS CLI sequence, three independent replays and nested geometry\n";
        auto odd_document = production;
        odd_document["layers"][1]["n_elem_min"] = 7;
        const auto odd_input = temporary.path / "odd.stack.json";
        write(odd_input, odd_document);
        const auto odd =
            invoke(executable, temporary.path / "odd", odd_input, 192, "--thickness-levels 2");
        odd.error(14, "THICKNESS_CONVERGENCE_INVALID_LEVELS: layer=1 P=7 min=2");
        files(odd, {});
        const auto minimum =
            invoke(executable, temporary.path / "minimum", inputs[1], 192, "--thickness-levels 3");
        minimum.error(14, "THICKNESS_CONVERGENCE_INVALID_LEVELS: layer=0 P=4 min=3");
        files(minimum, {});
        budget_boundary(stacks[1]);
        const auto budget =
            invoke(executable, temporary.path / "budget", inputs[1], 191, "--thickness-levels 2");
        // The completed coarse build may emit diagnostics before the fine-budget error.
        budget.error(14, budget_error, true);
        files(budget, {"grid-lv0.vtkhdf", "grid-lv0.eb.vtkhdf"});
        const auto coarse = grid(budget.directory / "grid-lv0.vtkhdf", nodes[0]);
        check(coarse.cells == 96 && coarse.axes == grids[0].axes,
              "partial output is valid coarse grid");
        eb(budget.directory / "grid-lv0.eb.vtkhdf");
        const auto zero =
            invoke(executable, temporary.path / "zero", inputs[1], 192, "--thickness-levels 0");
        zero.error(1, "invalid integer: 0");
        files(zero, {});
        std::cout << "PASS exact negative diagnostics and partial-output boundary\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL mesh_n8_thickness_cli_evidence: " << error.what() << '\n';
        return 1;
    }
    return 0;
}

// Synthetic acceptance only: [2,4]/[4,8]/[8,16], 96/192/384 cells, total 672, ratio 3.5.
// Automated acceptance verified library planning, sequence, replays and nested geometry.
// A separate persistent synthetic CLI batch verified the sequence, three replays and four
// negative cases: exits 14/14/14/1, including valid coarse-only output at B=191.
// The revised diagnostic contract permits coarse-build diagnostics before the exact final
// budget-error line; other negative cases retain exact error-only stderr checks.
// These mesh checks do not supply Q2/VEM three-level QoI, observed order or GCI.
// N8/RB-2 completion still requires downstream evidence with fixed physics and solver settings.
