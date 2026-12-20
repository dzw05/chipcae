#include "chipcae/mesh/cut/cut_distribution.hpp"
#include "support.hpp"

#include <bit>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h>

#ifdef CHIPCAE_TEST_JSONCONS
#include "chipcae/mesh/cut/detail/outline_nonconvex.hpp"
#include "chipcae/mesh/cut/outline_cut.hpp"
#include "chipcae/mesh/cut/region_cut.hpp"
#include "sha256.hpp"

#include <jsoncons/json.hpp>
#endif

namespace {
using namespace chipcae::mesh;
using namespace chipcae::mesh::cut;
struct Arguments {
    std::filesystem::path stack, polyset, out;
    Local levels = 0, nx = 1, ny = 1;
    bool nonconvex = false;
};
constexpr auto usage = "usage: k1_small_cell_distribution_report --stack <path> [--polyset <path>] "
                       "--levels <1|2|3> [--nx N --ny N] [--nonconvex-outline] --out <json>";
Local positive(std::string_view text) {
    Local n = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data() + text.size() || n <= 0)
        throw std::runtime_error("expected a positive integer: " + std::string(text));
    return n;
}
Arguments arguments(int argc, char** argv) {
    Arguments a;
    std::set<std::string> seen;
    for (int i = 1; i < argc; ++i) {
        const std::string flag = argv[i];
        if (!seen.insert(flag).second)
            throw std::runtime_error("duplicate option: " + flag);
        if (flag == "--nonconvex-outline") {
            a.nonconvex = true;
            continue;
        }
        if (flag != "--stack" && flag != "--polyset" && flag != "--out" && flag != "--levels" &&
            flag != "--nx" && flag != "--ny")
            throw std::runtime_error("unknown option: " + flag);
        if (++i == argc)
            throw std::runtime_error("missing value for " + flag);
        const std::string value = argv[i];
        if (flag == "--stack")
            a.stack = value;
        else if (flag == "--polyset")
            a.polyset = value;
        else if (flag == "--out")
            a.out = value;
        else if (flag == "--levels")
            a.levels = positive(value);
        else if (flag == "--nx")
            a.nx = positive(value);
        else if (flag == "--ny")
            a.ny = positive(value);
    }
    if (a.stack.empty() || a.out.empty() || a.levels < 1 || a.levels > 3 ||
        seen.contains("--nx") != seen.contains("--ny"))
        throw std::runtime_error(usage);
    // A report must not overwrite either explicitly supplied input.
    const auto normalized = [](const auto& p) { return std::filesystem::weakly_canonical(p); };
    if (normalized(a.out) == normalized(a.stack) ||
        (!a.polyset.empty() && normalized(a.out) == normalized(a.polyset)))
        throw std::runtime_error("output must differ from input paths");
    return a;
}
#ifdef CHIPCAE_TEST_JSONCONS
using Json = jsoncons::json;
struct Failure : std::runtime_error {
    Error error;
    explicit Failure(const Error& e) : std::runtime_error(e.path + ": " + e.reason), error(e) {}
};
template <class T>
T checked(Expected<T> value) {
    if (!value)
        throw Failure(value.error());
    return std::move(value.value());
}
template <class Range>
Json array(const Range& values) {
    auto result = Json::array();
    for (const auto& x : values)
        result.push_back(x);
    return result;
}
Json fields(const CutDistribution& d) {
    Json j;
#define FIELD(name) j[#name] = d.name
    FIELD(total_cells);
    FIELD(cut_cells);
    FIELD(sub_cells);
    FIELD(void_cells);
    FIELD(bad);
    FIELD(no_target);
    FIELD(width_deficit);
    FIELD(group_over_8);
    FIELD(chain_over_2);
    FIELD(groups);
    FIELD(groups_cross_coarsest);
    FIELD(groups_phi_mixed);
    FIELD(max_bad_per_column);
    FIELD(ambiguous_neighbor);
    FIELD(max_open_area_mismatch);
#undef FIELD
    j["theta_below"] = array(d.theta_below);
    j["tau_below"] = array(d.tau_below);
    j["target_rank"] = array(d.target_rank);
    j["by_layer"] = Json::object();
    for (const auto& [layer, counts] : d.by_layer)
        j["by_layer"][layer] = array(counts);
    return j;
}
std::string axes_digest(const HexMeshArrays& m) {
    // Canonical bytes: x, y, z, each prefixed by its uint64 length, followed by
    // IEEE-754 binary64 bit patterns. Integers and bit patterns are big endian.
    // Signed zero is preserved. Axes are validated as finite by cut_distribution.
    static_assert(sizeof(chipcae::Real) == 8 && std::numeric_limits<chipcae::Real>::is_iec559);
    std::string bytes;
    const auto append = [&](std::uint64_t bits) {
        for (int i = 7; i >= 0; --i)
            bytes.push_back(static_cast<char>((bits >> (8 * i)) & 255U));
    };
    for (const auto& axis : m.axes) {
        append(static_cast<std::uint64_t>(axis.size()));
        for (const auto x : axis)
            append(std::bit_cast<std::uint64_t>(x));
    }
    return sha256(bytes);
}
double peak_rss_mib() {
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        throw std::runtime_error("getrusage failed");
#ifdef __APPLE__
    return static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#else
    return static_cast<double>(usage.ru_maxrss) / 1024;
#endif
}
void write(const std::filesystem::path& path, const Json& json) {
    std::ofstream stream(path);
    stream << jsoncons::pretty_print(json) << '\n';
    stream.close();
    if (!stream)
        throw std::runtime_error("cannot write report: " + path.string());
}
int report(const Arguments& a) {
    const auto start = std::chrono::steady_clock::now();
    // Same preparation pipeline as preview/src/main.cpp: stack, sidecars with
    // database-unit/name checks, bounding grid, region planes, outline cutter.
    auto stack = checked(
        load_stack(a.stack, std::filesystem::path(K1_ROOT) / "schema/stack-0.2.schema.json"));
    std::set<std::filesystem::path> sidecars;
    if (!a.polyset.empty())
        sidecars.insert(a.polyset);
    else
        for (const auto& layer : stack.layers)
            if (layer.copper && layer.copper->polygons)
                sidecars.insert(a.stack.parent_path() / layer.copper->polygons->file);
    for (const auto& path : sidecars)
        if (std::filesystem::weakly_canonical(path) == std::filesystem::weakly_canonical(a.out))
            throw std::runtime_error("output must differ from sidecar paths");
    Polyset polygons;
    std::set<std::string> names;
    for (const auto& path : sidecars) {
        auto part = checked(read_polyset(path));
        if (polygons.dbu_m != 0 && polygons.dbu_m != part.dbu_m)
            throw std::runtime_error("polysets must use the same database unit");
        polygons.dbu_m = part.dbu_m;
        for (auto& layer : part.layers) {
            if (!names.insert(layer.name).second)
                throw std::runtime_error("duplicate polyset layer name: " + layer.name);
            polygons.layers.push_back(std::move(layer));
        }
    }
    if (stack.outline.polygon.empty() && names.contains("outline"))
        throw Failure({"outline.unsupported",
                       "external polyset outline is not supported; use an inline outline polygon"});
    auto bounding = stack;
    bounding.outline.polygon.clear();
    auto options = k1::options();
    // The mandated bimetal geometry table uses max_ratio=10. Use that common
    // measurement setting for every case, including the 10:1 FCBGA layer spacing.
    options.max_ratio = 10;
    options.levels = a.levels;
    options.ranks = 1;
    options.nx = a.nx;
    options.ny = a.ny;
    auto grid = sidecars.empty() ? build_tensor_grid(bounding, options)
                                 : build_tensor_grid(bounding, options, polygons);
    if (!grid) {
        const auto& e = grid.error();
        if (e.path == "HIERARCHY_INVALID" || e.path == "cell_budget") {
            Json j;
            j["levels"] = a.levels;
            j["infeasible"]["path"] = e.path;
            j["infeasible"]["reason"] = e.reason;
            write(a.out, j);
            return 0;
        }
        throw Failure(e);
    }
    auto m = std::move(grid.value());
    const auto planes = checked(region_cut_planes(stack, m));
    const auto cut = checked(a.nonconvex ? chipcae::mesh::cut::detail::apply_outline_cut_general(
                                               m, stack.outline, {}, planes)
                                         : apply_outline_cut(m, stack.outline, {}, planes));
    const auto d = checked(cut_distribution(m, cut ? *cut : CutLayerArrays{}, {a.levels - 1}));
    auto json = fields(d);
    json["axes_sha256"] = axes_digest(m);
    json["axes_encoding"] = "x,y,z; uint64 length then binary64 bits; all big endian";
    json["padding"] = array(m.grid_report.padding);
    json["levels"] = m.grid_report.levels;
    json["max_ratio"] = options.max_ratio;
    json["snap_tol"] = options.snap_tol;
    json["cell_budget"] = options.cell_budget;
    json["ranks"] = options.ranks;
    json["axis_lengths"] = array(std::array{m.axes[0].size(), m.axes[1].size(), m.axes[2].size()});
    const auto wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const auto rss = peak_rss_mib();
    json["wall_s"] = wall;
    json["peak_rss_mib"] = rss;
    write(a.out, json);
    std::cout << std::setprecision(17) << "MEASURE wall_s=" << wall << " rss_mib=" << rss << '\n';
    return 0;
}
#endif
} // namespace
int main(int argc, char** argv) {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard(argc, argv);
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << usage << '\n';
        return 0;
    }
    try {
        const auto a = arguments(argc, argv);
#ifdef CHIPCAE_TEST_JSONCONS
        return report(a);
#else
        (void)a;
        throw std::runtime_error("report loading requires CHIPCAE_ENABLE_JSONCONS=ON");
#endif
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
