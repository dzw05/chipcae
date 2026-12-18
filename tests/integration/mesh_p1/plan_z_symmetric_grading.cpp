#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif
#include "../../../preview/src/mesh_digest.hpp"
#include "support.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <set>
#include <sys/resource.h>
#ifdef CHIPCAE_TEST_JSONCONS
#include "chipcae/core/error_code.hpp"

#include <cstdlib>
#include <jsoncons/json.hpp>
#include <sys/wait.h>
#endif

namespace {
using namespace chipcae::mesh;
using chipcae::Real;
using k1::expect;
constexpr double um = 1e-6;
constexpr char interface_error[] =
    "interface adjacent size ratio exceeds max_ratio; refine layer counts";

void require(bool condition, const std::string& reason) {
    if (!condition)
        throw std::runtime_error(reason);
}
template <class T>
T value(Expected<T> result) {
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}
void close(double actual, double expected, bool ratio = false) {
    const double tolerance = (ratio ? 1e-12 : 1e-14) + 1e-12 * std::abs(expected);
    if (!std::isfinite(actual) || std::abs(actual - expected) > tolerance) {
        std::ostringstream message;
        message << std::setprecision(17) << "actual=" << actual << " expected=" << expected
                << " tolerance=" << tolerance;
        throw std::runtime_error(message.str());
    }
}
struct Runner {
    int failures = 0, checks = 0;
    void test(const std::string& name, const std::function<void()>& run) {
        ++checks;
        try {
            run();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    }
};
Layer layer(std::string name, double thickness, Local n = 1) {
    Layer l;
    l.name = std::move(name);
    l.kind = "Explicit";
    l.material = "fr4_eq";
    l.body = l.name;
    l.thickness = thickness;
    l.n_elem_min = n;
    return l;
}
StackModel single(double thickness, Local n, double q) {
    StackModel s;
    s.id = "symmetric-acceptance";
    s.symmetry = "none";
    s.package_type = "FCBGA";
    s.outline.box = {0, 0, .01, .005};
    s.layers = {layer("Core", thickness, n)};
    s.layers[0].grading = q;
    s.layers[0].grading_mode = GradingMode::Symmetric;
    return s;
}
StackModel board(double core = 1600 * um, Local n = 8) {
    auto s = single(core, n, 1.8);
    s.layers.insert(s.layers.begin(), layer("F.Cu", 35 * um));
    s.layers.push_back(layer("B.Cu", 35 * um));
    s.layers[0].material = s.layers[2].material = "cu";
    return s;
}
GridOptions options(double max_ratio = 2) {
    GridOptions o;
    o.nx = o.ny = 4;
    o.max_ratio = max_ratio;
    return o;
}
void rejected(const StackModel& s,
              const GridOptions& o,
              const std::string& path,
              const std::string& reason) {
    // Both real entry points must diagnose the same first error, including in planning mode.
    auto candidates = hierarchy_candidates(s, o);
    auto mesh = build_tensor_grid(s, o);
    auto check = [&](const auto& result, const char* entry) {
        require(!result,
                std::string(entry) + " unexpectedly accepted invalid input; wanted " + path + ": " +
                    reason);
        require(result.error().path == path && result.error().reason == reason,
                std::string(entry) + " wanted " + path + ": " + reason + "; got " +
                    result.error().path + ": " + result.error().reason);
    };
    check(candidates, "hierarchy_candidates");
    check(mesh, "build_tensor_grid");
}
std::vector<double> widths(const HexMeshArrays& mesh) {
    const auto& z = mesh.axes[2];
    require(z.size() >= 2, "z axis must have cells");
    std::vector<double> dz;
    for (std::size_t k = 1; k < z.size(); ++k) {
        require(std::isfinite(z[k]) && z[k] > z[k - 1], "finite strictly increasing z axis");
        dz.push_back(z[k] - z[k - 1]);
    }
    return dz;
}
double adjacent(double a, double b) {
    return std::max(a / b, b / a);
}
HexMeshArrays
accepted(const StackModel& s, const GridOptions& o, const Polyset* polygons = nullptr) {
    auto candidates = value(hierarchy_candidates(s, o));
    require(
        std::any_of(candidates.begin(), candidates.end(), [](const auto& c) { return c.feasible; }),
        "at least one feasible hierarchy candidate");
    auto mesh =
        polygons ? value(build_tensor_grid(s, o, *polygons)) : value(build_tensor_grid(s, o));
    const auto& report = mesh.grid_report;
    const auto& selected = candidates.at(static_cast<std::size_t>(report.levels - 1));
    expect(selected.feasible, "selected candidate is feasible");
    expect(selected.nx0 == report.level_axes.front()[0].size() - 1 &&
               selected.ny0 == report.level_axes.front()[1].size() - 1,
           "selected candidate matches actual coarse axes");
    std::vector<Local> counts;
    double end = 0;
    std::size_t k = 0;
    const auto dz = widths(mesh);
    for (const auto& l : s.layers) {
        counts.push_back(l.n_elem_min);
        double total = 0;
        for (Local j = 0; j < l.n_elem_min; ++j)
            total += dz.at(k++);
        close(total, l.thickness);
        end += l.thickness;
        close(mesh.axes[2].at(k), end);
    }
    require(k == dz.size(), "no layer was split or extra z cells added");
    require(value(layer_divisions(s, mesh)) == counts, "exact layer_divisions");
    close(mesh.axes[2].front(), 0);
    close(mesh.axes[2].back(), end);
    for (std::size_t i = 1; i < dz.size(); ++i)
        require(adjacent(dz[i - 1], dz[i]) <= o.max_ratio + 1e-12 + 1e-12 * o.max_ratio,
                "actual axis adjacent size ratios (including both interfaces)");
    return mesh;
}
void symmetric_widths(const std::vector<double>& actual,
                      std::size_t begin,
                      const std::vector<double>& expected) {
    for (std::size_t k = 0; k < expected.size(); ++k) {
        close(actual.at(begin + k), expected[k]);
        close(actual.at(begin + k), actual.at(begin + expected.size() - 1 - k));
        if (k)
            close(actual.at(begin + k) / actual.at(begin + k - 1),
                  expected[k] / expected[k - 1],
                  true);
    }
}
void two_layer() {
    auto s = board();
    const auto mesh = accepted(s, options());
    const auto dz = widths(mesh);
    const double a = 800 * um / (1 + 1.8 + 1.8 * 1.8 + 1.8 * 1.8 * 1.8);
    symmetric_widths(dz, 1, {a, 1.8 * a, 3.24 * a, 5.832 * a, 5.832 * a, 3.24 * a, 1.8 * a, a});
    close(dz[1], (25000.0 / 371) * um);
    close(dz[8], (25000.0 / 371) * um);
    require(dz[1] < 70 * um && dz[8] < 70 * um, "both Core interface cells below 70 um");
    close(adjacent(dz[0], dz[1]), 5000.0 / 2597, true);
    close(adjacent(dz[8], dz[9]), 5000.0 / 2597, true);
    close(adjacent(dz[4], dz[5]), 1, true);
    double maximum = 0;
    for (std::size_t k = 2; k <= 8; ++k)
        maximum = std::max(maximum, adjacent(dz[k - 1], dz[k]));
    close(maximum, 1.8, true);
    close(std::accumulate(dz.begin() + 1, dz.begin() + 9, 0.0), 1600 * um);
    close(mesh.axes[2].back(), 1670 * um);
    expect(mesh.axes[0].size() == 5 && mesh.axes[1].size() == 5 && mesh.axes[2].size() == 11,
           "two layer board axis lengths 5/5/11");
    expect(mesh.elem_gid.size() == 160, "4*4*10 dense board cells");
    expect(mesh.attr_table.layers.at("Core") == 2 && mesh.attr_table.layers.at("B.Cu") == 3,
           "Core index 1, B.Cu index 2 (attribute layer IDs are one-based)");
    for (std::size_t i = 0; i < mesh.node_layer.size(); ++i) {
        const auto k = i % 11;
        expect(mesh.node_layer[i] == (k <= 1   ? 0
                                      : k <= 9 ? 1
                                               : 2),
               "every Core z cell retains original layer index");
    }
    std::cout << std::setprecision(17) << "board nz=10 dense=160 end=" << mesh.axes[2].back()
              << " interface_dz=" << dz[1] << " ratio=" << adjacent(dz[0], dz[1]) << '\n';
}
void thin_core(Local n) {
    auto s = board(200 * um, n);
    const auto mesh = accepted(s, options());
    const auto dz = widths(mesh);
    if (n == 3) {
        symmetric_widths(dz, 1, {1000 * um / 19, 1800 * um / 19, 1000 * um / 19});
        close(adjacent(dz[0], dz[1]), 200.0 / 133, true);
        close(adjacent(dz[3], dz[4]), 200.0 / 133, true);
    } else {
        symmetric_widths(dz, 1, {250 * um / 7, 450 * um / 7, 450 * um / 7, 250 * um / 7});
        close(adjacent(dz[0], dz[1]), 50.0 / 49, true);
        close(adjacent(dz[4], dz[5]), 50.0 / 49, true);
    }
}
StackModel four_layer(Local n) {
    auto s = board(200 * um, n);
    s.layers.insert(s.layers.begin() + 1, layer("In1.Cu", 18 * um));
    s.layers.insert(s.layers.end() - 1, layer("In2.Cu", 18 * um));
    s.layers[1].material = s.layers[3].material = "cu";
    return s;
}
void real_four_layer() {
    const auto mesh = accepted(four_layer(4), options());
    const auto dz = widths(mesh);
    close(adjacent(dz[0], dz[1]), 35.0 / 18, true);
    close(adjacent(dz[1], dz[2]), 125.0 / 63, true);
    close(adjacent(dz[5], dz[6]), 125.0 / 63, true);
    close(adjacent(dz[6], dz[7]), 35.0 / 18, true);
    symmetric_widths(dz, 2, {250 * um / 7, 450 * um / 7, 450 * um / 7, 250 * um / 7});
    // n=3 would give (1000/19)/18 = 500/171 > 2 at both inner copper interfaces.
    close((1000.0 / 19) / 18, 500.0 / 171, true);
}

// Exact bytes, in addition to the public preview digest, guard old arithmetic and snapping.
std::string mesh_bytes(const HexMeshArrays& mesh) {
    std::string bytes;
    auto ints = [&](const auto& values) {
        chipcae::preview::detail::append_i64(bytes, static_cast<std::int64_t>(values.size()));
        for (auto v : values)
            chipcae::preview::detail::append_i64(bytes, static_cast<std::int64_t>(v));
    };
    auto reals = [&](const auto& values) {
        for (auto v : values)
            chipcae::preview::detail::append_f64(bytes, v);
    };
    for (const auto& axis : mesh.axes) {
        chipcae::preview::detail::append_i64(bytes, static_cast<std::int64_t>(axis.size()));
        reals(axis);
    }
    reals(mesh.vertices);
    ints(mesh.hex);
    ints(mesh.node_gid);
    ints(mesh.elem_gid);
    ints(mesh.node_layer);
    ints(mesh.attribute);
    return bytes;
}
void monotone_success(double q) {
    auto s = single(1, 4, q);
    // Default-constructed layer deliberately omits the new member.
    s.layers[0] = layer("Core", 1, 4);
    s.layers[0].grading = q;
    auto explicit_mode = s;
    explicit_mode.layers[0].grading_mode = GradingMode::Monotone;
    const auto a = accepted(s, options()), b = accepted(explicit_mode, options());
    expect(mesh_bytes(a) == mesh_bytes(b), "default and explicit monotone exact mesh encoding");
    expect(chipcae::preview::detail::digest(a).sha256 == chipcae::preview::detail::digest(b).sha256,
           "default and explicit monotone identical SHA-256");
    // Independent directional oracle ensures the new mode cannot replace the legacy path.
    const double first = 1 / (1 + q + q * q + q * q * q);
    const auto dz = widths(a);
    for (std::size_t k = 0; k < 4; ++k)
        close(dz[k], first * std::pow(q, static_cast<int>(k)));
}
void references() {
    auto s = board();
    s.layers[1].regions.push_back({"die", "silicon", "die-body", {s.outline.box, {}}});
    s.activation_groups = {{"core", {"layer:Core"}}, {"selected", {"region:die", "body:B.Cu"}}};
    auto control = s;
    // Uniform geometry has identical per-layer attributes and references.
    control.layers[1].grading = 1;
    control.layers[1].grading_mode = GradingMode::Monotone;
    const auto a = accepted(s, options(100)), b = accepted(control, options(100));
    const auto& t = a.attr_table;
    const auto& u = b.attr_table;
    expect(t.layers == u.layers && t.materials == u.materials && t.bodies == u.bodies &&
               t.references == u.references && a.attribute == b.attribute,
           "mode leaves material/body/region/activation and cell attributes unchanged");
    expect(t.entries.size() == u.entries.size(), "no additional attribute entries");
    for (std::size_t i = 0; i < t.entries.size(); ++i) {
        const auto& x = t.entries[i];
        const auto& y = u.entries[i];
        expect(x.layer == y.layer && x.region == y.region && x.material == y.material &&
                   x.body == y.body,
               "exact attribute record");
    }
    expect(t.layers == std::map<std::string, Local>{{"F.Cu", 1}, {"Core", 2}, {"B.Cu", 3}},
           "layer names and order retained");
    const auto die = t.references.at("region:die");
    expect(die.size() == 1 && t.references.at("body:die-body") == die &&
               t.references.at("group:core") == t.references.at("layer:Core"),
           "region and activation resolve to original Core");
    auto selected = die;
    const auto& bottom = t.references.at("body:B.Cu");
    selected.insert(selected.end(), bottom.begin(), bottom.end());
    std::sort(selected.begin(), selected.end());
    expect(t.references.at("group:selected") == selected, "mixed activation group preserved");
    for (std::size_t e = 0; e < a.elem_gid.size(); ++e) {
        const auto k = static_cast<std::size_t>(a.elem_gid[e]) % 10;
        const auto& record = t.entries.at(static_cast<std::size_t>(a.attribute[e] - 1));
        require(record.layer == (k == 0   ? "F.Cu"
                                 : k == 9 ? "B.Cu"
                                          : "Core"),
                "cell_layer maps both symmetric halves to the same Core");
        if (k > 0 && k < 9)
            expect(record.region == "die" && record.material == t.materials.at("silicon") &&
                       record.body == t.bodies.at("die-body"),
                   "Core region material/body map");
    }
}
StackModel assembly() {
    auto s = board();
    s.layers[1].regions.push_back({"corner", "silicon", "corner", {{0, 0, .0005, .0005}, {}}});
    s.layers.push_back(layer("extra-200", 200 * um));
    s.layers.push_back(layer("extra-300", 300 * um));
    return s;
}
void assembly_memory() {
    const auto s = assembly();
    const auto o = options(100);
    const auto mesh = accepted(s, o);
    const auto candidates = value(hierarchy_candidates(s, o));
    for (const auto& [L, x, y, equations] :
         {std::array<std::size_t, 4>{2, 20, 10, 64575}, {3, 10, 5, 17325}}) {
        const auto& row = candidates.at(L);
        require(row.L == static_cast<int>(L) && row.nx0 == x && row.ny0 == y &&
                    row.padded_cells == 0 && row.feasible,
                "assembly exact feasible candidate");
        expect(3 * (2 * row.nx0 + 1) * (2 * row.ny0 + 1) * 25 == equations,
               "assembly coarse equation count");
    }
    const auto& report = mesh.grid_report;
    expect(mesh.axes[0].size() == 81 && mesh.axes[1].size() == 41 && mesh.axes[2].size() == 13,
           "assembly axis counts 80/40/12");
    expect(report.levels == 4 && report.rule == 1 && report.N_L == 17325 &&
               report.padding == std::array<std::size_t, 2>{0, 0},
           "assembly rule=1, L=3, four levels, zero padding");
    const auto dense = (mesh.axes[0].size() - 1) * (mesh.axes[1].size() - 1) * 12;
    expect(dense == 38400 && o.cell_budget == 50000 && o.cell_budget - dense == 11600,
           "default dense budget headroom 11600");
    close(static_cast<double>(o.cell_budget - dense) / o.cell_budget, .232, true);
    require(value(layer_divisions(s, mesh)) == std::vector<Local>{1, 8, 1, 1, 1},
            "assembly retains extra layers and original five layer indices");
    std::cout << "assembly nx=80 ny=40 nz=12 dense=38400 budget=50000 remaining=11600 (23.2%) "
                 "padding=0 rule=1 L=3 N_L=17325\n";
}

#ifdef CHIPCAE_TEST_JSONCONS
namespace fs = std::filesystem;
using Json = jsoncons::ojson;
#ifndef CHIPCAE_ENABLE_ECAD
constexpr char copper_unavailable[] = "polygon copper rasterization requires CHIPCAE_ENABLE_ECAD";
#endif
std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "open " + path.string());
    return {std::istreambuf_iterator<char>(in), {}};
}
void write(const fs::path& path, const Json& input) {
    std::ofstream out(path);
    out << input << '\n';
    out.close();
    require(bool(out), "write " + path.string());
}
struct Temporary {
    fs::path path = fs::current_path() /
                    ("symmetric acceptance ' " +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temporary() { expect(fs::create_directory(path), "create isolated build temporary directory"); }
    ~Temporary() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};
const fs::path schema = fs::path(K1_ROOT) / "schema/stack-0.2.schema.json";
struct Fixture {
    fs::path path;
    Json original;
    std::size_t core;
    Fixture(const fs::path& destination, bool four)
        : path(destination / "inputs"), core(four ? 2 : 1) {
        const fs::path source = fs::path(K1_ROOT) / "tests/integration/import_cli/golden" /
                                (four ? "board_4layer" : "board_2layer");
        fs::copy(source, path, fs::copy_options::recursive);
        original = Json::parse(read(path / "stack.json"));
        // Copy the complete directory; the loader checks original relative sidecar digests.
        for (const auto& entry : fs::recursive_directory_iterator(source))
            if (entry.is_regular_file())
                require(read(entry.path()) == read(path / fs::relative(entry.path(), source)),
                        "fixture copy preserves every byte, including sidecars");
    }
    Json symmetric(Local n) const {
        auto j = original;
        j["layers"][core]["n_elem_min"] = n;
        j["layers"][core]["grading"] = 1.8;
        j["layers"][core]["grading_mode"] = "symmetric";
        return j;
    }
    StackModel load(const Json& j) const {
        write(path / "stack.json", j);
        return value(load_stack(path / "stack.json", schema));
    }
};
void same_loaded_properties(const StackModel& a, const StackModel& b, std::size_t core) {
    require(a.id == b.id && a.unit == b.unit && a.symmetry == b.symmetry &&
                a.package_type == b.package_type && a.activation_groups == b.activation_groups &&
                a.outline.box == b.outline.box && a.outline.polygon == b.outline.polygon &&
                a.layers.size() == b.layers.size(),
            "loaded stack structure preserved exactly");
    for (std::size_t i = 0; i < a.layers.size(); ++i) {
        const auto& x = a.layers[i];
        const auto& y = b.layers[i];
        require(x.name == y.name && x.kind == y.kind && x.material == y.material &&
                    x.body == y.body &&
                    std::bit_cast<std::uint64_t>(x.thickness) ==
                        std::bit_cast<std::uint64_t>(y.thickness) &&
                    x.regions.size() == y.regions.size() &&
                    x.copper.has_value() == y.copper.has_value(),
                "loaded layer order/name/material/body/thickness/regions/copper preserved");
        if (i != core)
            require(x.n_elem_min == y.n_elem_min && x.grading_mode == y.grading_mode &&
                        std::bit_cast<std::uint64_t>(x.grading) ==
                            std::bit_cast<std::uint64_t>(y.grading),
                    "non-Core grading unchanged");
        if (x.copper) {
            require(x.copper->metal == y.copper->metal &&
                        x.copper->orientation == y.copper->orientation &&
                        x.copper->role == y.copper->role &&
                        x.copper->polygons.has_value() == y.copper->polygons.has_value(),
                    "copper properties retained");
            if (x.copper->polygons)
                require(x.copper->polygons->file == y.copper->polygons->file &&
                            x.copper->polygons->layer == y.copper->polygons->layer,
                        "copper relative sidecar references unchanged");
        }
    }
}
void loaded_mode(bool four, const std::string& mode) {
    Temporary temp;
    Fixture fixture(temp.path, four);
    const auto baseline = fixture.load(fixture.original);
    auto j = fixture.original;
    if (mode == "missing")
        j["layers"][fixture.core].erase("grading_mode");
    if (mode != "missing")
        j["layers"][fixture.core]["grading_mode"] = mode;
    const auto s = fixture.load(j);
    require(s.layers[fixture.core].grading_mode ==
                (mode == "symmetric" ? GradingMode::Symmetric : GradingMode::Monotone),
            "load_stack explicitly maps missing/monotone/symmetric");
    same_loaded_properties(s, baseline, fixture.core);
}
void loaded_geometry(bool four, Local n) {
    Temporary temp;
    Fixture fixture(temp.path, four);
    const auto baseline = fixture.load(fixture.original);
    const auto s = fixture.load(fixture.symmetric(n));
    same_loaded_properties(s, baseline, fixture.core);
    if (four && n == 3) {
        rejected(s, options(), "layers", interface_error);
        return;
    }
    const auto polygons = value(read_polyset(fixture.path / "stack.polyset"));
#ifndef CHIPCAE_ENABLE_ECAD
    // Planning still validates grading; only polygon materialization needs ECAD.
    const auto candidates = value(hierarchy_candidates(s, options()));
    require(
        std::any_of(candidates.begin(), candidates.end(), [](const auto& c) { return c.feasible; }),
        "frozen board has a feasible hierarchy without ECAD");
    const auto result = build_tensor_grid(s, options(), polygons);
    require(!result && result.error().path == "copper" &&
                result.error().reason == copper_unavailable,
            "frozen polygon copper requires ECAD after grading validation");
    return;
#endif
    const auto mesh = accepted(s, options(), &polygons);
    const auto dz = widths(mesh);
    if (four) {
        symmetric_widths(dz, 2, {250 * um / 7, 450 * um / 7, 450 * um / 7, 250 * um / 7});
        close(adjacent(dz[1], dz[2]), 125.0 / 63, true);
        close(adjacent(dz[5], dz[6]), 125.0 / 63, true);
    } else {
        const double a = (25000.0 / 371) * um;
        symmetric_widths(dz, 1, {a, 1.8 * a, 3.24 * a, 5.832 * a, 5.832 * a, 3.24 * a, 1.8 * a, a});
        close(adjacent(dz[0], dz[1]), 5000.0 / 2597, true);
        close(adjacent(dz[8], dz[9]), 5000.0 / 2597, true);
    }
}
Json json_stack(const StackModel& s) {
    // Test fixture serialization deliberately does not use the legacy stack writer, which
    // is outside this card and currently drops grading_mode on a round trip.
    Json j;
    j["id"] = s.id;
    j["unit"] = "m";
    j["symmetry"] = "none";
    j["package_type"] = "FCBGA";
    j["outline"]["box"] = Json::array();
    for (auto coordinate : s.outline.box)
        j["outline"]["box"].push_back(coordinate);
    j["layers"] = Json::array();
    for (const auto& l : s.layers) {
        Json row;
        row["name"] = l.name;
        row["kind"] = l.kind;
        row["material"] = l.material;
        row["body"] = l.body;
        row["thickness"] = l.thickness;
        row["n_elem_min"] = l.n_elem_min;
        row["grading"] = l.grading;
        if (l.grading_mode == GradingMode::Symmetric)
            row["grading_mode"] = "symmetric";
        if (!l.regions.empty()) {
            row["regions"] = Json::array();
            for (const auto& r : l.regions) {
                Json region;
                region["name"] = r.name;
                region["material"] = r.material;
                region["body"] = r.body;
                region["footprint"]["box"] = Json::array();
                for (auto coordinate : r.footprint.box)
                    region["footprint"]["box"].push_back(coordinate);
                row["regions"].push_back(region);
            }
        }
        j["layers"].push_back(row);
    }
    return j;
}
std::string shell(const std::string& text) {
    std::string quoted = "'";
    for (char c : text)
        quoted += c == '\'' ? "'\\''" : std::string(1, c);
    return quoted + "'";
}
HexMeshArrays preview_memory(StackModel s, const fs::path& root, const GridOptions& o) {
    // Reproduce preview's bounding_stack and original polyset handling for its digest.
    s.outline.polygon.clear();
    Polyset polygons;
    std::set<fs::path> files;
    for (const auto& l : s.layers)
        if (l.copper && l.copper->polygons)
            files.insert(root / l.copper->polygons->file);
    for (const auto& file : files) {
        auto part = value(read_polyset(file));
        if (polygons.layers.empty())
            polygons.dbu_m = part.dbu_m;
        polygons.layers.insert(polygons.layers.end(), part.layers.begin(), part.layers.end());
    }
    return files.empty() ? value(build_tensor_grid(s, o))
                         : value(build_tensor_grid(s, o, polygons));
}
void preview(const fs::path& executable, bool assembled) {
    require(fs::is_regular_file(executable), "required real preview executable exists");
    Temporary temp;
    const auto input = temp.path / "inputs" / "stack.json";
    if (assembled) {
        fs::create_directory(input.parent_path());
        write(input, json_stack(assembly()));
    } else {
        Fixture fixture(temp.path, false);
        write(input, fixture.symmetric(8));
    }
    const auto command = "cd " + shell(temp.path.string()) + " && exec " +
                         shell(executable.string()) +
                         " inputs/stack.json -o preview --nx 4 --ny 4 --levels 0 --max-ratio " +
                         (assembled ? "100" : "2") + " >stdout 2>stderr";
    const int status = std::system(command.c_str());
    require(status != -1, "preview process launched");
    const auto out = read(temp.path / "stdout"), err = read(temp.path / "stderr");
    std::cout << "preview " << (assembled ? "assembly" : "board") << " raw_status=" << status
              << "\nstdout:\n"
              << out << "stderr:\n"
              << err;
    require(!out.empty() && out.back() == '\n', "complete LF-terminated event stream");
    std::vector<Json> events;
    std::istringstream lines(out);
    std::string line;
    while (std::getline(lines, line))
        events.push_back(Json::parse(line));
#ifndef CHIPCAE_ENABLE_ECAD
    if (!assembled) {
        require(WIFEXITED(status) && WEXITSTATUS(status) == chipcae::ErrorCode::INPUT_INVALID,
                "polygon preview without ECAD exits normally with INPUT_INVALID");
        const std::array<std::string, 3> stages = {"load", "mesh", "error"};
        require(events.size() == stages.size(), "exactly three events without ECAD");
        for (std::size_t i = 0; i < stages.size(); ++i)
            require(events[i].at("stage").as<std::string>() == stages[i], "load,mesh,error order");
        const auto message = std::string("copper: ") + copper_unavailable;
        require(events.back().at("message").as<std::string>() == message &&
                    err.find(message) != std::string::npos,
                "polygon preview reports the exact ECAD error in JSON and stderr");
        require(!fs::exists(temp.path / "preview.vtkhdf"), "failed preview writes no grid");
        return;
    }
#endif
    require(WIFEXITED(status) && WEXITSTATUS(status) == 0,
            "real preview must exit normally with 0");
    const std::array<std::string, 4> stages = {"load", "mesh", "write", "success"};
    require(events.size() == stages.size(), "exactly four events");
    for (std::size_t i = 0; i < stages.size(); ++i)
        require(events[i].at("stage").as<std::string>() == stages[i],
                "load,mesh,write,success order");
    const auto& success = events.back();
    const auto message = Json::parse(success.at("message").as<std::string>());
    for (const auto& [key, expected] : {std::pair<const char*, int>{"nz", assembled ? 12 : 10},
                                        {"cell_budget", 50000},
                                        {"max_ratio", assembled ? 100 : 2},
                                        {"padded_cells", 0},
                                        {"L", assembled ? 3 : 0},
                                        {"nx0", assembled ? 10 : 4},
                                        {"ny0", assembled ? 5 : 4}}) {
        require(success.at(key).as<int>() == expected && message.at(key).as<int>() == expected,
                std::string("structured success and message: ") + key);
    }
    const auto grid = success.at("grid").as<std::string>();
    require(fs::is_regular_file(temp.path / grid), "reported output grid exists");
    require(message.at("grid").as<std::string>() == grid, "message grid path agrees");
    const auto s = value(load_stack(input, schema));
    const auto mesh = preview_memory(s, input.parent_path(), options(assembled ? 100 : 2));
    const auto digest = chipcae::preview::detail::digest(mesh);
    for (const auto& key : {"mesh_sha256", "cell_count", "node_count", "void_cells"})
        require(success.at(key) == message.at(key), "digest/count fields match success.message");
    require(success.at("mesh_sha256").as<std::string>() == digest.sha256,
            "CLI mesh_sha256 equals same-input in-memory digest including original polyset");
    require(success.at("cell_count").as<std::size_t>() == digest.cells &&
                success.at("node_count").as<std::size_t>() == digest.nodes &&
                success.at("void_cells").as<std::size_t>() == digest.void_cells,
            "actual CLI counts match memory; dense count does not substitute for active cells");
    const auto dense = (mesh.axes[0].size() - 1) * (mesh.axes[1].size() - 1) * digest.nz;
    expect(dense == (assembled ? 38400 : 160), "CLI same-input dense axis product");
    std::cout << "preview verified dense=" << dense << " nz=" << digest.nz
              << " padding=" << digest.padded_cells << " sha256=" << digest.sha256 << '\n';
}
void full_tests(Runner& r, const fs::path& executable) {
    for (bool four : {false, true}) {
        const auto name = four ? "four-layer" : "two-layer";
        for (const std::string mode : {"missing", "monotone", "symmetric"})
            r.test(std::string("load ") + name + " " + mode, [&] { loaded_mode(four, mode); });
        r.test(std::string("load ") + name + " legacy descending", [&] {
            Temporary temp;
            Fixture fixture(temp.path, four);
            auto j = fixture.original;
            j["layers"][fixture.core].erase("grading_mode");
            j["layers"][fixture.core]["grading"] = .8;
            const auto s = fixture.load(j);
            expect(s.layers[fixture.core].grading_mode == GradingMode::Monotone,
                   "missing mode with legal q<1 maps to monotone");
            close(s.layers[fixture.core].grading, .8, true);
        });
        r.test(std::string("load ") + name + " explicit descending monotone", [&] {
            Temporary temp;
            Fixture fixture(temp.path, four);
            auto j = fixture.original;
            j["layers"][fixture.core]["grading"] = .8;
            j["layers"][fixture.core]["grading_mode"] = "monotone";
            const auto s = fixture.load(j);
            expect(s.layers[fixture.core].grading_mode == GradingMode::Monotone,
                   "explicit monotone permits q<1");
        });
        const std::vector<Json> invalid_modes{
            Json(42), Json(true), Json::null(), Json::array(), Json("unknown"), Json("Symmetric")};
        for (std::size_t i = 0; i < invalid_modes.size(); ++i)
            r.test(std::string("reject load ") + name + " invalid mode " + std::to_string(i), [&] {
                Temporary temp;
                Fixture fixture(temp.path, four);
                auto j = fixture.original;
                j["layers"][fixture.core]["grading_mode"] = invalid_modes[i];
                write(fixture.path / "stack.json", j);
                const auto result = load_stack(fixture.path / "stack.json", schema);
                require(!result, "bad grading_mode cannot silently fall back");
                require(result.error().path.starts_with("$/layers/") &&
                            !result.error().reason.empty(),
                        "schema diagnoses invalid layer field");
            });
        r.test(std::string("reject load ") + name + " symmetric q<1", [&] {
            Temporary temp;
            Fixture fixture(temp.path, four);
            auto j = fixture.symmetric(four ? 4 : 8);
            j["layers"][fixture.core]["grading"] = .8;
            write(fixture.path / "stack.json", j);
            const auto result = load_stack(fixture.path / "stack.json", schema);
            require(!result && result.error().path.starts_with("$/layers/"),
                    "schema rejects symmetric q<1 before parsing");
        });
    }
    r.test("frozen two-layer copied Core geometry", [] { loaded_geometry(false, 8); });
    r.test("frozen four-layer copied Core n=3 rejects", [] { loaded_geometry(true, 3); });
    r.test("frozen four-layer copied Core n=4 passes", [] { loaded_geometry(true, 4); });
    r.test("real preview standalone frozen board", [&] { preview(executable, false); });
    r.test("real preview synthetic assembly default budget", [&] { preview(executable, true); });
}
#endif

int snapped_endpoint() {
    StackModel stack;
    stack.id = "snapped-endpoint";
    stack.outline.box = {0, 0, 1, 1};
    Layer base;
    base.name = "base";
    base.kind = "Explicit";
    base.material = "organic";
    base.thickness = 0x1.ffffffffffffep-1;
    Layer top = base;
    top.name = "top";
    top.thickness = 0x1.88p-52;
    top.n_elem_min = 3;
    top.grading = 1.25;
    top.grading_mode = GradingMode::Symmetric;
    stack.layers = {base, top};
    GridOptions options;
    options.max_ratio = 1e18;

    // Three top cells cross the spacing boundary at 1. The last nominal width
    // rounds away there, but the layer endpoint is one representable step above 1.
    const auto candidates = hierarchy_candidates(stack, options);
    const auto mesh = build_tensor_grid(stack, options);
    if (!candidates || !mesh) {
        std::cerr << "increasing snapped axis rejected: "
                  << (!candidates ? candidates.error().reason : mesh.error().reason) << '\n';
        return 1;
    }
    if (!std::any_of(candidates.value().begin(), candidates.value().end(), [](const auto& c) {
            return c.feasible;
        })) {
        std::cerr << "planning did not find a feasible hierarchy\n";
        return 1;
    }
    const std::array<double, 5> expected{
        0, 0x1.ffffffffffffep-1, 0x1.fffffffffffffp-1, 1, 0x1.0000000000001p+0};
    const auto& axis = mesh.value().axes[2];
    if (axis.size() != expected.size()) {
        std::cerr << "unexpected z cell count\n";
        return 1;
    }
    for (std::size_t i = 0; i < axis.size(); ++i) {
        // Absolute tolerance 2^-55 is one quarter of the minimum spacing.
        if (!std::isfinite(axis[i]) || std::abs(axis[i] - expected[i]) > 0x1p-55 ||
            (i > 0 && !(axis[i] > axis[i - 1]))) {
            std::cerr << "incorrect or non-increasing snapped z point " << i << '\n';
            return 1;
        }
    }
    return 0;
}

void memory_tests(Runner& r) {
    r.test("increasing snapped endpoint across spacing boundary",
           [] { expect(snapped_endpoint() == 0, "snapped endpoint regression"); });
    r.test("two-layer 35/1600/35 um symmetric n=8 q=1.8", two_layer);
    for (Local n : {3, 4})
        r.test("synthetic 35/200/35 um n=" + std::to_string(n), [&] { thin_core(n); });
    r.test("real four-layer 35/18/200/18/35 um n=4", real_four_layer);
    r.test("real four-layer n=3 rejects 500/171 interface ratio",
           [] { rejected(four_layer(3), options(), "layers", interface_error); });
    r.test("properties, regions, activation references, cell_layer", references);
    r.test("assembly hierarchy and dense budget", assembly_memory);
    r.test("assembly max_ratio=2 rejects specifically at B.Cu/extra-200", [] {
        // The board prefix must pass first, so an earlier board rejection cannot satisfy this test.
        (void)accepted(board(), options());
        // Remove only the preceding board layers to independently identify the failing pair.
        auto pair = single(35 * um, 1, 1);
        pair.layers[0].name = "B.Cu";
        pair.layers.push_back(layer("extra-200", 200 * um));
        rejected(pair, options(), "layers", interface_error);
        rejected(assembly(), options(), "layers", interface_error);
    });
    r.test("q=1 does not exempt 35/1600/35 um interfaces", [] {
        auto s = board();
        s.layers[1].grading = 1;
        rejected(s, options(), "layers", interface_error);
    });
    for (Local n : {1, 2, 3, 5, 8}) {
        for (double q : {1.0,
                         1.8,
                         2.0,
                         std::nextafter(1.0, 2.0),
                         std::nextafter(std::nextafter(1.0, 2.0), 2.0)}) {
            std::ostringstream name;
            name << std::setprecision(17) << "scan n=" << n << " q=" << q;
            r.test(name.str(), [&] {
                // Independent power oracle in extended precision, not the production recurrence.
                // At q=2, T=S makes every dz an exact power of two, including the boundary.
                std::vector<long double> weights;
                long double sum = 0;
                for (Local k = 0; k < n; ++k) {
                    const auto w = std::pow(static_cast<long double>(q), std::min(k, n - 1 - k));
                    weights.push_back(w);
                    sum += w;
                }
                const double thickness = q == 2 ? static_cast<double>(sum) : 1;
                const auto mesh = accepted(single(thickness, n, q), options());
                std::vector<double> expected;
                for (auto w : weights)
                    expected.push_back(static_cast<double>(thickness * w / sum));
                std::cout << std::setprecision(17) << "scan measured n=" << n << " q=" << q
                          << " end=" << mesh.axes[2].back() << " dz=";
                for (auto dz : widths(mesh))
                    std::cout << dz << ',';
                std::cout << '\n';
                symmetric_widths(widths(mesh), 0, expected);
            });
        }
        for (double q : {.8, .4, std::nextafter(1.0, 0.0)})
            r.test("reject symmetric q<1 n=" + std::to_string(n) + " q=" + std::to_string(q), [&] {
                rejected(
                    single(1, n, q), options(), "layers/grading", "symmetric grading must be >= 1");
            });
        r.test("reject q>max_ratio even n=1/2 n=" + std::to_string(n), [&] {
            rejected(single(1, n, std::nextafter(2.0, 3.0)),
                     options(),
                     "layers/grading",
                     "adjacent size ratio exceeds max_ratio");
        });
    }
    for (double q : {0.0,
                     -1.0,
                     std::numeric_limits<double>::infinity(),
                     -std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN()})
        r.test("invalid grading " + std::to_string(q), [&] {
            rejected(single(1, 3, q), options(), "layers", "invalid thickness, count or grading");
        });
    for (double thickness : {0.0,
                             -1.0,
                             std::numeric_limits<double>::infinity(),
                             std::numeric_limits<double>::quiet_NaN()})
        r.test("invalid thickness takes priority over q<1 " + std::to_string(thickness), [&] {
            rejected(single(thickness, 3, .4),
                     options(),
                     "layers",
                     "invalid thickness, count or grading");
        });
    for (Local n : {0, -1})
        r.test("invalid count keeps earlier plan_axes diagnostic n=" + std::to_string(n), [&] {
            rejected(single(1, n, 1.8),
                     options(),
                     "cell_budget",
                     "minimum layer counts exceed budget; revise n_elem_min explicitly");
        });
    const std::vector<std::pair<std::string, StackModel>> overflows{
        {"nonfinite half-weight", single(1, 2051, 2)},
        {"nonfinite sum with finite half-weights", single(1, 2047, 2)},
        {"nonfinite dz product", single(std::numeric_limits<double>::max(), 3, 2)},
        {"dz underflows to zero", single(std::numeric_limits<double>::denorm_min(), 2, 1)}};
    for (const auto& [name, s] : overflows)
        r.test(name, [&] { rejected(s, options(), "layers/grading", "grading overflow"); });
    r.test("accumulated and snapped endpoint overflow", [] {
        auto s = single(std::numeric_limits<double>::max() * .75, 1, 1);
        auto top = s.layers[0];
        top.name = "top";
        s.layers.push_back(top);
        rejected(s, options(), "layers/grading", "grading overflow");
    });
    r.test("large start makes axis points coincide", [] {
        auto s = single(std::ldexp(1.0, 100), 1, 1);
        auto top = layer("top", 1);
        top.grading_mode = GradingMode::Symmetric;
        s.layers.push_back(top);
        rejected(
            s, options(std::numeric_limits<double>::max()), "layers/grading", "grading overflow");
    });
    for (bool left : {true, false}) {
        r.test(left ? "left interface exact diagnostic" : "right interface exact diagnostic", [&] {
            auto s = single(6, 4, 2);     // dz=[1,2,2,1], average=1.5, edge=1.
            auto cu = layer("Cu", .5, 2); // dz=.25, giving interface ratio exactly 4.
            if (left)
                s.layers.insert(s.layers.begin(), cu);
            else
                s.layers.push_back(cu);
            rejected(s, options(), "layers", interface_error);
            auto o = options();
            o.kz_min = 2;
            const auto suffix =
                left
                    ? " [kz_min=2 lower=Cu upper=Core dz_lower=0.25 dz_upper=1 ratio=4 max_ratio=2]"
                    : " [kz_min=2 lower=Core upper=Cu dz_lower=1 dz_upper=0.25 ratio=4 "
                      "max_ratio=2]";
            rejected(s, o, "layers", std::string(interface_error) + suffix);
        });
    }
    r.test("kz_min rejection precedes invalid symmetric q", [] {
        auto o = options();
        o.kz_min = 4;
        rejected(single(1, 3, .4), o, "layers/kz_min", "KZ_BELOW_MIN layer=0 kz=3 min=4");
    });
    r.test("symmetric internal roundoff uses Core/Core diagnostic without tolerance", [] {
        auto o = options(1.1);
        o.kz_min = 4;
        rejected(single(1, 8, 1.1),
                 o,
                 "layers",
                 std::string(interface_error) +
                     " [kz_min=4 lower=Core upper=Core dz_lower=0.13035983624218916 "
                     "dz_upper=0.14339581986640812 ratio=1.1000000000000003 "
                     "max_ratio=1.1000000000000001]");
    });
    for (double q : {.8, 1.0, 1.8})
        r.test("legacy default/explicit monotone bytes q=" + std::to_string(q),
               [&] { monotone_success(q); });
    for (bool explicit_mode : {false, true}) {
        r.test(explicit_mode ? "explicit monotone interface rejection"
                             : "default interface rejection",
               [&] {
                   auto s = board();
                   s.layers[1] = layer("Core", 1600 * um, 8);
                   if (explicit_mode)
                       s.layers[1].grading_mode = GradingMode::Monotone;
                   rejected(s, options(), "layers", interface_error);
               });
        r.test(explicit_mode ? "explicit monotone original roundoff rejection"
                             : "default original roundoff rejection",
               [&] {
                   auto s = single(1, 4, 1.1);
                   s.layers[0] = layer("Core", 1, 4);
                   s.layers[0].grading = 1.1;
                   if (explicit_mode)
                       s.layers[0].grading_mode = GradingMode::Monotone;
                   auto o = options(1.1);
                   rejected(s, o, "layers", interface_error);
                   o.kz_min = 4;
                   rejected(s,
                            o,
                            "layers",
                            std::string(interface_error) +
                                " [kz_min=4 lower=Core upper=Core dz_lower=0.26071967248437833 "
                                "dz_upper=0.28679163973281624 ratio=1.1000000000000003 "
                                "max_ratio=1.1000000000000001]");
               });
    }
}
} // namespace

int main(int argc, char** argv) {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    const auto start = std::chrono::steady_clock::now();
    Runner runner;
    memory_tests(runner);
#ifdef CHIPCAE_TEST_JSONCONS
    runner.test("full configuration requires real CLI argument",
                [&] { expect(argc == 2, "HDF5+JSONCONS must supply preview executable"); });
    if (argc == 2)
        full_tests(runner, fs::absolute(argv[1]));
#else
    (void)argv;
    runner.test("minimal configuration runs all memory tests without arguments",
                [&] { expect(argc == 1, "minimal build requires no CLI argument"); });
#endif
    const auto seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    // Linux ru_maxrss is KiB; macOS reports bytes.
#ifdef __APPLE__
    const double peak_mib = usage.ru_maxrss / (1024.0 * 1024.0);
#else
    const double peak_mib = usage.ru_maxrss / 1024.0;
#endif
    runner.test("runtime under 120 seconds and peak RSS under 2048 MiB",
                [&] { expect(seconds <= 120 && peak_mib <= 2048, "acceptance resource bounds"); });
    std::cout << "checks=" << runner.checks << " failures=" << runner.failures
              << " elapsed_seconds=" << seconds << " peak_rss_MiB=" << peak_mib << '\n';
    return runner.failures ? 1 : 0;
}
