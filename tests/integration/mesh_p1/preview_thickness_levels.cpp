#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif
#include "../../../preview/src/mesh_digest.hpp"
#include "chipcae/mesh/cut/outline_cut.hpp"
#include "chipcae/mesh/cut/region_cut.hpp"
#include "support.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <hdf5.h>
#include <iostream>
#include <jsoncons/json.hpp>
#include <jsoncons/json_cursor.hpp>
#include <map>
#include <regex>
#include <sys/wait.h>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Json = jsoncons::ojson;
using k1::expect;

const std::vector<std::string> business_keys{"grid",
                                             "max_ratio",
                                             "n0",
                                             "nx0",
                                             "ny0",
                                             "L",
                                             "padded_cells",
                                             "void_cells",
                                             "nz",
                                             "node_count",
                                             "cell_count",
                                             "cut_cell_count",
                                             "mesh_sha256",
                                             "cell_budget",
                                             "min_elems_per_layer",
                                             "copper_area_m2"};
constexpr int production_budget = 1000000;

std::string shell(const std::string& value) {
    std::string out = "'";
    for (char c : value)
        out += c == '\'' ? "'\\''" : std::string(1, c);
    return out + "'";
}
std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    expect(bool(input), "open subprocess stream");
    return {std::istreambuf_iterator<char>(input), {}};
}
struct TempDirectory {
    fs::path path = fs::temp_directory_path() /
                    ("chipcae-preview-thickness-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDirectory() { expect(fs::create_directory(path), "create temporary directory"); }
    ~TempDirectory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};
struct Run {
    fs::path dir;
    int status;
    std::string output, diagnostic;
    std::vector<std::string> lines;

    void exit_code(int expected) const {
        if (!WIFEXITED(status) || WEXITSTATUS(status) != expected)
            throw std::runtime_error("expected exit " + std::to_string(expected) +
                                     ", actual system status " + std::to_string(status) +
                                     "\nstdout:\n" + output + "stderr:\n" + diagnostic);
    }
    std::string success() const {
        exit_code(0);
        std::string result;
        for (const auto& line : lines) {
            if (Json::parse(line).at("stage").as<std::string>() == "success") {
                expect(result.empty(), "only one success event");
                result = line;
            }
        }
        expect(!result.empty() && result == lines.back(), "final success event");
        return result;
    }
};
Run invoke(const fs::path& executable, const fs::path& dir, const std::string& args) {
    fs::create_directories(dir);
    const auto command = "cd " + shell(dir.string()) + " && " + shell(executable.string()) + " " +
                         args + " >stdout 2>stderr";
    const int status = std::system(command.c_str());
    Run result{dir, status, read(dir / "stdout"), read(dir / "stderr"), {}};
    expect(!result.output.empty() && result.output.back() == '\n', "LF-terminated event output");
    std::size_t start = 0;
    while (start < result.output.size()) {
        const auto end = result.output.find('\n', start);
        result.lines.push_back(result.output.substr(start, end - start + 1));
        Json::parse(result.lines.back());
        start = end + 1;
    }
    return result;
}
std::string parameters(const fs::path& input, int minimum = 4, int budget = production_budget) {
    return shell(input.string()) + " --nx 2 --ny 2 --levels 1 --max-ratio 10" +
           " --min-elems-per-layer " + std::to_string(minimum) + " --cell-budget " +
           std::to_string(budget) + " -o grid";
}
std::vector<std::string> keys(const Json& object) {
    std::vector<std::string> result;
    for (const auto& member : object.object_range())
        result.emplace_back(member.key());
    return result;
}
// Count raw object members before DOM parsing can discard duplicate keys.
std::map<std::string, int> member_counts(const std::string& raw) {
    std::map<std::string, int> result;
    int depth = 0;
    for (jsoncons::json_string_cursor cursor(raw); !cursor.done(); cursor.next()) {
        const auto& event = cursor.current();
        using Type = jsoncons::staj_event_type;
        if (event.event_type() == Type::begin_object || event.event_type() == Type::begin_array)
            ++depth;
        else if (event.event_type() == Type::end_object || event.event_type() == Type::end_array)
            --depth;
        else if (event.event_type() == Type::key && depth == 1)
            ++result[event.get<std::string>()];
    }
    return result;
}
void summary_keys(const std::string& raw, const std::vector<std::string>& expected) {
    const auto top = Json::parse(raw);
    const auto message_raw = top.at("message").as<std::string>();
    const auto message = Json::parse(message_raw);
    expect(keys(message) == expected, "exact ordered business keys in message");
    auto top_keys = std::vector<std::string>{"stage", "progress"};
    top_keys.insert(top_keys.end(), expected.begin(), expected.end());
    top_keys.push_back("message");
    expect(keys(top) == top_keys, "exact ordered top-level keys");
    const auto top_counts = member_counts(raw), message_counts = member_counts(message_raw);
    for (const auto& key : expected) {
        expect(top_counts.at(key) == 1 && message_counts.at(key) == 1,
               "each business key occurs exactly once per object");
        expect(top.at(key) == message.at(key), "top-level and message values agree");
    }
}
std::vector<std::string> sequence_keys(bool opening = false) {
    auto result = business_keys;
    if (opening)
        result.push_back("opening_area_m2");
    result.insert(result.end(), {"thickness_levels", "cost_ratio"});
    return result;
}
void no_outputs(const Run& run) {
    for (const auto& entry : fs::recursive_directory_iterator(run.dir))
        expect(entry.path().extension() != ".vtkhdf", "error produces no VTKHDF outputs");
}
void error_event(const Run& run, int code, const std::string& expected) {
    run.exit_code(code);
    const auto last = Json::parse(run.lines.back());
    expect(last.at("stage").as<std::string>() == "error", "final error event");
    const auto message = last.at("message").as<std::string>();
    if (message.find(expected) == std::string::npos)
        throw std::runtime_error("expected error containing '" + expected + "', got '" + message +
                                 "'");
    int terminal = 0;
    for (const auto& line : run.lines) {
        const auto stage = Json::parse(line).at("stage").as<std::string>();
        expect(stage != "success", "failure emits no success");
        if (stage == "error")
            ++terminal;
    }
    expect(terminal == 1, "exactly one terminal error");
}
std::int64_t cells(const fs::path& path) {
    const auto file = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
    expect(file >= 0, "open VTKHDF");
    const auto dataset = H5Dopen2(file, "/VTKHDF/NumberOfCells", H5P_DEFAULT);
    if (dataset < 0) {
        H5Fclose(file);
        throw std::runtime_error("open NumberOfCells");
    }
    const auto space = H5Dget_space(dataset);
    const auto count = H5Sget_simple_extent_npoints(space);
    std::int64_t result = 0;
    const auto status =
        count == 1 ? H5Dread(dataset, H5T_NATIVE_INT64, H5S_ALL, H5S_ALL, H5P_DEFAULT, &result)
                   : -1;
    H5Sclose(space);
    H5Dclose(dataset);
    H5Fclose(file);
    expect(status >= 0 && result > 0, "positive scalar NumberOfCells");
    return result;
}
std::string expected_digest(const fs::path& input) {
    using namespace chipcae::mesh;
    auto loaded = load_stack(input, fs::path(K1_ROOT) / "schema/stack-0.2.schema.json");
    expect(bool(loaded), "load independent production stack");
    auto stack = std::move(loaded.value());
    for (auto& layer : stack.layers)
        layer.n_elem_min = std::max(layer.n_elem_min, Local{4});
    auto bounding_stack = stack;
    bounding_stack.outline.polygon.clear();
    GridOptions options;
    options.nx = options.ny = 2;
    options.levels = 1;
    options.max_ratio = 10;
    options.cell_budget = production_budget;
    auto mesh = build_tensor_grid(bounding_stack, options);
    expect(bool(mesh), "build independent production mesh");
    const auto planes = cut::region_cut_planes(stack, mesh.value());
    expect(bool(planes), "independent region cut planes");
    const auto cut = cut::apply_outline_cut(mesh.value(), stack.outline, {}, planes.value());
    expect(bool(cut), "independent production outline cut");
    return chipcae::preview::detail::digest(mesh.value()).sha256;
}
} // namespace

int main(int argc, char** argv) {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    int failures = 0;
    const auto test = [&](const std::string& name, auto body) {
        try {
            body();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    };
    try {
        expect(argc == 2, "one preview executable argument");
        TempDirectory temporary;
        const auto executable = fs::absolute(argv[1]);
        const auto fixture =
            fs::path(K1_ROOT) / "tests/fixtures/mesh/step_ring_chamfer_lid.stack.json";
        const auto args = parameters(fixture);
        const auto baseline = invoke(executable, temporary.path / "baseline", args);
        const auto sequence =
            invoke(executable, temporary.path / "sequence", args + " --thickness-levels 2");

        test("baseline_keys", [&] {
            const auto raw = baseline.success();
            summary_keys(raw, business_keys);
            const auto event = Json::parse(raw);
            const auto message = Json::parse(event.at("message").as<std::string>());
            for (const auto* key : {"thickness_levels", "cost_ratio", "kz_min", "layer_kz"})
                expect(!event.contains(key) && !message.contains(key), "no opt-in keys by default");
            expect(event.at("mesh_sha256").as<std::string>() == expected_digest(fixture),
                   "baseline digest equals independently built production mesh");
        });
        test("byte_identical_default", [&] {
            const auto d = baseline.success(), s = sequence.success();
            const auto start = s.find(",\"thickness_levels\":");
            const auto end = s.find(",\"message\":", start);
            expect(start != std::string::npos && end != std::string::npos,
                   "sequence suffix exists");
            const auto n = s.substr(start, end - start);
            const std::regex suffix(
                R"(^,"thickness_levels":\[\[[0-9]+(,[0-9]+)*\](,\[[0-9]+(,[0-9]+)*\]){2}\],"cost_ratio":3\.5$)");
            expect(std::regex_match(n, suffix), "exact array suffix and literal cost_ratio 3.5");
            std::string escaped;
            for (const char c : n) {
                if (c == '"')
                    escaped += '\\';
                escaped += c;
            }
            auto expected = d;
            const auto message_end = expected.rfind("}\"}\n");
            expect(message_end != std::string::npos, "baseline message closing object brace");
            expected.insert(message_end, escaped);
            const auto message_start = expected.find(",\"message\":");
            expect(message_start != std::string::npos, "baseline message delimiter");
            expected.insert(message_start, n);
            expect(s == expected, "complete success event byte equality including LF");
            summary_keys(s, sequence_keys());
            std::size_t next = 0;
            for (const auto& line : baseline.lines) {
                if (Json::parse(line).at("stage").as<std::string>() == "success")
                    continue;
                while (next < sequence.lines.size() && sequence.lines[next] != line)
                    ++next;
                expect(next < sequence.lines.size(), "unchanged ordered baseline progress bytes");
                ++next;
            }
        });
        test("sequence_event_values", [&] {
            const auto raw = sequence.success();
            summary_keys(raw, sequence_keys());
            const auto event = Json::parse(raw), base = Json::parse(baseline.success());
            const auto& levels = event.at("thickness_levels");
            expect(levels.is_array() && levels.size() == 3, "three thickness arrays");
            const int expected[3][3] = {{2, 2, 2}, {4, 4, 4}, {8, 8, 8}};
            for (std::size_t i = 0; i < 3; ++i) {
                expect(levels[i].is_array() && levels[i].size() == 3, "one kz per fixture layer");
                for (std::size_t j = 0; j < 3; ++j)
                    expect((levels[i][j].is_int64() || levels[i][j].is_uint64()) &&
                               levels[i][j].as<int>() == expected[i][j],
                           "exact integer P/2, P, 2P values");
            }
            // Exact comparison is required: 7/2 is exactly representable in binary.
            expect(event.at("cost_ratio").is_number() && event.at("cost_ratio").as<double>() == 3.5,
                   "numeric cost ratio exactly 3.5");
            expect(event.at("min_elems_per_layer").as<int>() == 4, "production layer minimum");
            expect(event.at("cell_budget").as<int>() == production_budget &&
                       event.at("cell_budget") == base.at("cell_budget"),
                   "unchanged production budget");
            const auto ordered = keys(event);
            const auto digest_key = std::find(ordered.begin(), ordered.end(), "mesh_sha256");
            expect(digest_key != ordered.end() && std::distance(digest_key, ordered.end()) >= 3 &&
                       digest_key[1] == "cell_budget" && digest_key[2] == "min_elems_per_layer",
                   "budget and minimum immediately follow digest");
        });
        test("sequence_files", [&] {
            const auto event = Json::parse(sequence.success());
            for (const auto* stem : {"grid", "grid-lv0", "grid-lv2"})
                for (const auto* suffix : {".vtkhdf", ".eb.vtkhdf"})
                    expect(fs::is_regular_file(sequence.dir / (std::string(stem) + suffix)),
                           "all three grids and EB companions exist");
            const auto c0 = cells(sequence.dir / "grid-lv0.vtkhdf");
            const auto c1 = cells(sequence.dir / "grid.vtkhdf");
            const auto c2 = cells(sequence.dir / "grid-lv2.vtkhdf");
            expect(2 * c0 == c1 && c2 == 2 * c1, "exact retained cell ratio 1:2:4");
            expect(c1 == event.at("cell_count").as<std::int64_t>(), "production event cell count");
            expect(c1 == cells(baseline.dir / "grid.vtkhdf"), "baseline file production count");
            expect(event.at("mesh_sha256") == Json::parse(baseline.success()).at("mesh_sha256"),
                   "baseline and production event digests agree");
            expect(event.at("mesh_sha256").as<std::string>() == expected_digest(fixture),
                   "sequence digest equals independent production mesh");
        });
        test("opening_layer_note", [&] {
            auto stack = Json::parse(R"({"id":"synthetic_opening","unit":"m",
                "symmetry":"none","package_type":"test","outline":{"box":[0,0,0.01,0.01]},
                "layers":[{"name":"mask","kind":"Patterned","material":"organic_eq",
                "thickness":0.001,"n_elem_min":1,"grading":1,
                "copper":{"metal":"copper","fraction":0.25,"role":"opening"}}]})");
            const auto input = temporary.path / "opening.stack.json";
            std::ofstream(input) << stack;
            expect(bool(chipcae::mesh::load_stack(
                       input, fs::path(K1_ROOT) / "schema/stack-0.2.schema.json")),
                   "schema-valid synthetic constant-fraction opening stack");
            const auto opening = invoke(executable,
                                        temporary.path / "opening",
                                        parameters(input) + " --thickness-levels 2");
            summary_keys(opening.success(), sequence_keys(true));
        });
        const std::vector<std::pair<std::string, std::string>> option_errors{
            {"--thickness-levels", "missing value for --thickness-levels"},
            {"--thickness-levels 0", "invalid integer: 0"},
            {"--thickness-levels -3", "invalid integer: -3"},
            {"--thickness-levels abc", "invalid integer: abc"},
            {"--thickness-levels 1.5", "invalid integer: 1.5"},
            {"--thickness-levels 2147483648", "invalid integer: 2147483648"},
            {"--thickness-levels 2 --thickness-levels 3", "duplicate option: --thickness-levels"},
            {"--Thickness-Levels 2", "unexpected argument: --Thickness-Levels"},
            {"--thickness-levels 2 --surface custom.eb.vtkhdf",
             "--surface cannot be combined with --thickness-levels"},
            {"--kz-min 2 --thickness-levels 2",
             "--kz-min cannot be combined with --thickness-levels"},
            {"--thickness-levels 2 --kz-min 2",
             "--kz-min cannot be combined with --thickness-levels"}};
        for (std::size_t i = 0; i < option_errors.size(); ++i)
            test("option_errors/" + option_errors[i].first, [&] {
                const auto run = invoke(executable,
                                        temporary.path / ("option-" + std::to_string(i)),
                                        args + " " + option_errors[i].first);
                error_event(run, 1, option_errors[i].second);
                no_outputs(run);
            });
        test("events_file_after_missing_numeric_value", [&] {
            const auto run = invoke(executable,
                                    temporary.path / "missing-with-events",
                                    args + " --thickness-levels --events-file events.jsonl");
            error_event(run, 1, "invalid integer: --events-file");
            expect(read(run.dir / "events.jsonl") == run.output,
                   "pre-scan mirrors numeric argument error to later events file");
            no_outputs(run);
        });
        for (const auto* stem : {"grid", "grid-lv0", "grid-lv2"})
            for (const auto* suffix : {".vtkhdf", ".eb.vtkhdf"})
                test("events_path_alias/" + std::string(stem) + suffix, [&] {
                    const auto dir = temporary.path / (std::string(stem) + suffix);
                    fs::create_directories(dir);
                    fs::create_symlink("events.jsonl", dir / (std::string(stem) + suffix));
                    const auto run = invoke(
                        executable, dir, args + " --thickness-levels 2 --events-file events.jsonl");
                    error_event(run, 1, "events file must differ from grid and surface paths");
                    expect(run.lines.size() == 1, "path conflict rejected before loading");
                    expect(read(dir / "events.jsonl") == run.output,
                           "canonical alias error mirrored to events file");
                    for (const auto& entry : fs::directory_iterator(dir))
                        if (entry.path().extension() == ".vtkhdf")
                            expect(entry.is_symlink(), "no grid written over event alias");
                });
        test("auxiliary_output_path_alias", [&] {
            const auto dir = temporary.path / "output-alias";
            fs::create_directories(dir);
            std::ofstream(dir / "grid-lv0.vtkhdf") << "existing grid";
            fs::create_symlink("grid-lv0.vtkhdf", dir / "grid-lv2.eb.vtkhdf");
            const auto run = invoke(executable, dir, args + " --thickness-levels 2");
            error_event(run, 1, "surface and grid paths must differ");
            expect(run.lines.size() == 1, "output aliases rejected before loading");
            expect(read(dir / "grid-lv0.vtkhdf") == "existing grid", "existing grid preserved");
            expect(fs::is_symlink(dir / "grid-lv2.eb.vtkhdf"), "existing alias preserved");
        });
        test("invalid_levels/odd_production", [&] {
            const auto run = invoke(executable,
                                    temporary.path / "odd",
                                    parameters(fixture, 5) + " --thickness-levels 2");
            error_event(run, 14, "THICKNESS_CONVERGENCE_INVALID_LEVELS: layer=0 P=5 min=2");
            no_outputs(run);
        });
        test("invalid_levels/below_minimum", [&] {
            const auto run =
                invoke(executable, temporary.path / "below", args + " --thickness-levels 3");
            error_event(run, 14, "THICKNESS_CONVERGENCE_INVALID_LEVELS: layer=0 P=4 min=3");
            no_outputs(run);
        });
        test("budget_stops_before_production", [&] {
            const auto event = Json::parse(baseline.success());
            expect(event.at("padded_cells").as<int>() == 0,
                   "explicit levels=1 baseline has no hierarchy padding");
            const auto dense = event.at("cell_count").as<int>() + event.at("void_cells").as<int>();
            expect(dense > 1 && dense % 2 == 0, "positive even dense production count");
            const auto run = invoke(executable,
                                    temporary.path / "budget",
                                    parameters(fixture, 4, dense - 1) + " --thickness-levels 2");
            // The fixture's region-refined XY bypasses the requested-XY precheck;
            // the dense-grid budget guard uses the existing hierarchy error mapping.
            error_event(run, 4, "HIERARCHY_INVALID: ");
            const auto message = Json::parse(run.lines.back()).at("message").as<std::string>();
            expect(message.starts_with("HIERARCHY_INVALID: "), "hierarchy error path prefix");
            expect(message.find("budget") != std::string::npos, "dense grid budget diagnostic");
            for (const auto* suffix : {".vtkhdf", ".eb.vtkhdf"}) {
                expect(fs::is_regular_file(run.dir / (std::string("grid-lv0") + suffix)),
                       "coarse grid and EB retained with odd budget ceil");
                for (const auto* stem : {"grid-lv2", "grid"})
                    expect(!fs::exists(run.dir / (std::string(stem) + suffix)),
                           "fine failure prevents fine and production outputs");
            }
        });
    } catch (const std::exception& error) {
        ++failures;
        std::cerr << "FAIL setup: " << error.what() << '\n';
    }
    std::cout << failures << " failing acceptance cases\n";
    return failures == 0 ? 0 : 1;
}
