#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif
#include "chipcae/core/error_code.hpp"
#include "chipcae/core/parse_floating.hpp"
#include "chipcae/core/version.hpp"
#include "data_path.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#ifdef CHIPCAE_PREVIEW_ENABLED
#include "chipcae/mesh/background/column_hierarchy.hpp"
#include "chipcae/mesh/background/copper_map.hpp"
#include "chipcae/mesh/background/memory_budget.hpp"
#include "chipcae/mesh/background/tensor_grid.hpp"
#include "chipcae/mesh/background/thickness_levels.hpp"
#include "chipcae/mesh/background/vtkhdf_writer.hpp"
#include "chipcae/mesh/cut/detail/outline_nonconvex.hpp"
#include "chipcae/mesh/cut/outline_cut.hpp"
#include "chipcae/mesh/cut/region_cut.hpp"
#include "mesh_digest.hpp"
#include "mesh_error_map.hpp"
#ifdef CHIPCAE_ENABLE_MPI
#include <mpi.h>
#endif
#endif

namespace {
std::string quote(const std::string& text) {
    std::string result = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < text.size(); ++i) {
        auto c = static_cast<unsigned char>(text[i]);
        if (c >= 128) {
            std::size_t length = c >= 0xc2 && c <= 0xdf   ? 2
                                 : c >= 0xe0 && c <= 0xef ? 3
                                 : c >= 0xf0 && c <= 0xf4 ? 4
                                                          : 0;
            bool valid = length && i + length <= text.size();
            for (std::size_t j = 1; valid && j < length; ++j) {
                auto next = static_cast<unsigned char>(text[i + j]);
                valid = next >= 0x80 && next <= 0xbf;
                if (j == 1)
                    valid = valid && !(c == 0xe0 && next < 0xa0) && !(c == 0xed && next >= 0xa0) &&
                            !(c == 0xf0 && next < 0x90) && !(c == 0xf4 && next >= 0x90);
            }
            if (valid) {
                result.append(text, i, length);
                i += length - 1;
            } else {
                result += "\\ufffd";
            }
            continue;
        }
        if (c == '"' || c == '\\') {
            result += '\\';
            result += static_cast<char>(c);
        } else if (c < 32) {
            result += "\\u00";
            result += hex[c >> 4];
            result += hex[c & 15];
        } else {
            result += static_cast<char>(c);
        }
    }
    return result + '"';
}
void event(const std::string& stage,
           double progress,
           const std::string& message,
           std::ostream* events = nullptr) {
    int rank = 0;
#if defined(CHIPCAE_PREVIEW_ENABLED) && defined(CHIPCAE_ENABLE_MPI)
    int initialized = 0;
    MPI_Initialized(&initialized);
    if (initialized)
        MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    if (rank != 0 && stage != "error")
        return;
#endif
    std::ostringstream line;
    if (stage == "success" && message.size() >= 2 && message.front() == '{' &&
        message.back() == '}')
        line << "{\"stage\":" << quote(stage) << ",\"progress\":" << progress << ','
             << message.substr(1, message.size() - 2) << ",\"message\":" << quote(message) << "}\n";
    else
        line << "{\"stage\":" << quote(stage) << ",\"progress\":" << progress
             << ",\"message\":" << quote(message) << "}\n";
    const auto text = line.str();
    std::cout << text << std::flush;
    if (rank == 0 && events)
        *events << text << std::flush;
}
#ifdef CHIPCAE_PREVIEW_ENABLED
using chipcae::preview::detail::digest;
#endif
#ifdef CHIPCAE_PREVIEW_ENABLED
int integer(const std::string& value, bool zero) {
    int n = 0;
    auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), n);
    if (error != std::errc{} || end != value.data() + value.size() || n < (zero ? 0 : 1))
        throw std::runtime_error("invalid integer: " + value);
    return n;
}
struct MeshFailure : std::runtime_error {
    chipcae::mesh::Error error;
    explicit MeshFailure(const chipcae::mesh::Error& value)
        : std::runtime_error(value.path + ": " + value.reason), error(value) {}
};
int exit_code(const chipcae::mesh::Error& error) {
    return chipcae::solve::mesh_error_code(error).code();
}
bool same_path(const std::filesystem::path& a, const std::filesystem::path& b) {
    if (std::filesystem::weakly_canonical(a) == std::filesystem::weakly_canonical(b))
        return true;
    std::error_code error;
    return std::filesystem::equivalent(a, b, error);
}
template <class T>
T checked(chipcae::mesh::Expected<T> result) {
    if (!result)
        throw MeshFailure(result.error());
    return std::move(result.value());
}
template <class T>
T checked_io(chipcae::mesh::Expected<T> result) {
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}
struct CopperColumnAreas {
    chipcae::Real background = 0;
    chipcae::Real raster = 0;
};
CopperColumnAreas copper_column_areas(const chipcae::mesh::HexMeshArrays& mesh, std::size_t li) {
    using chipcae::mesh::level0_dense;
    const auto& x = mesh.axes[0];
    const auto& y = mesh.axes[1];
    const std::size_t nx = x.size() - 1, ny = y.size() - 1;
    const std::size_t offset = static_cast<std::size_t>(mesh.copper_layer_of_layer[li]) * nx * ny;
    CopperColumnAreas result;
    for (std::size_t j = 0; j < ny; ++j)
        for (std::size_t i = 0; i < nx; ++i) {
            const auto c = level0_dense(static_cast<std::uint32_t>(nx),
                                        static_cast<std::uint32_t>(ny),
                                        static_cast<std::uint32_t>(i),
                                        static_cast<std::uint32_t>(j));
            const chipcae::Real area = (x[i + 1] - x[i]) * (y[j + 1] - y[j]);
            result.background += area;
            result.raster += mesh.copper_phi[offset + c] * area;
        }
    return result;
}
int run(int argc, char** argv, std::ostream* events, int rank) {
    using namespace chipcae::mesh;
    std::filesystem::path input, output, surface, polyset, events_path;
    GridOptions options;
    std::optional<int> min_elems_per_layer;
    std::optional<int> thickness_levels_min;
    bool nonconvex_outline = false;
    bool report_layer_kz = false;
#ifdef CHIPCAE_ENABLE_MPI
    int world_size = 1;
    MPI_Comm_size(MPI_COMM_WORLD, &world_size);
    options.ranks = world_size;
#endif
    std::set<std::string> seen;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-o" || arg == "--surface" || arg == "--polyset" || arg == "--nx" ||
            arg == "--ny" || arg == "--levels" || arg == "--max-ratio" || arg == "--cell-budget" ||
            arg == "--min-elems-per-layer" || arg == "--kz-min" || arg == "--coarse-eq-cap" ||
            arg == "--events-file" || arg == "--thickness-levels") {
            if (!seen.insert(arg).second)
                throw std::runtime_error("duplicate option: " + arg);
            if (++i == argc || std::string(argv[i]).empty())
                throw std::runtime_error("missing value for " + arg);
            std::string value = argv[i];
            if (arg == "-o")
                output = value;
            else if (arg == "--surface")
                surface = value;
            else if (arg == "--events-file")
                events_path = value;
            else if (arg == "--polyset")
                polyset = value;
            else if (arg == "--nx")
                options.nx = integer(value, false);
            else if (arg == "--ny")
                options.ny = integer(value, false);
            else if (arg == "--cell-budget")
                options.cell_budget = integer(value, false);
            else if (arg == "--coarse-eq-cap")
                options.coarse_eq_cap = integer(value, false);
            else if (arg == "--min-elems-per-layer")
                min_elems_per_layer = integer(value, false);
            else if (arg == "--thickness-levels")
                thickness_levels_min = integer(value, false);
            else if (arg == "--kz-min") {
                options.kz_min = integer(value, false);
                report_layer_kz = true;
            } else if (arg == "--max-ratio") {
                double ratio = 0;
                if (!chipcae::parse_floating(value, ratio) || !std::isfinite(ratio) || ratio < 1)
                    throw std::runtime_error("invalid max ratio: " + value);
                options.max_ratio = ratio;
            } else
                options.levels = integer(value, true);
        } else if (arg == "--nonconvex-outline") {
            if (!seen.insert(arg).second)
                throw std::runtime_error("duplicate option: " + arg);
            nonconvex_outline = true;
        } else if (arg.starts_with('-') || !input.empty()) {
            throw std::runtime_error("unexpected argument: " + arg);
        } else {
            input = arg;
        }
    }
    if (input.empty() || output.empty())
        throw std::runtime_error("input and -o are required; use --help for usage");
    if (seen.contains("--nx") != seen.contains("--ny"))
        throw std::runtime_error("--nx and --ny must be supplied together");
    if (thickness_levels_min && !surface.empty())
        throw std::runtime_error("--surface cannot be combined with --thickness-levels");
    if (thickness_levels_min && report_layer_kz)
        throw std::runtime_error("--kz-min cannot be combined with --thickness-levels");
    if (thickness_levels_min && options.ranks > 1)
        throw std::runtime_error("--thickness-levels requires a single rank");
    auto stem = output;
    if (stem.extension() == ".vtkhdf" || stem.filename() == ".vtkhdf")
        stem = stem.parent_path() /
               stem.filename().string().substr(0, stem.filename().string().size() - 7);
    auto grid_path = std::filesystem::path(stem.string() + ".vtkhdf");
    if (!surface.empty() && same_path(surface, grid_path))
        throw std::runtime_error("surface and grid paths must differ");
    if (!events_path.empty() && (same_path(events_path, grid_path) ||
                                 (!surface.empty() && same_path(events_path, surface))))
        throw std::runtime_error("events file must differ from grid and surface paths");
    const std::array<std::filesystem::path, 3> level_stems{
        stem.string() + "-lv0", stem, stem.string() + "-lv2"};
    if (thickness_levels_min) {
        std::vector<std::filesystem::path> paths;
        for (const auto& level_stem : level_stems) {
            paths.emplace_back(level_stem.string() + ".vtkhdf");
            paths.emplace_back(level_stem.string() + ".eb.vtkhdf");
        }
        for (std::size_t i = 0; i < paths.size(); ++i) {
            if (!events_path.empty() && same_path(events_path, paths[i]))
                throw std::runtime_error("events file must differ from grid and surface paths");
            for (std::size_t j = 0; j < i; ++j)
                if (same_path(paths[i], paths[j]))
                    throw std::runtime_error("surface and grid paths must differ");
        }
    }
    Expected<ResolvedCellBudget> budget =
        ResolvedCellBudget{options.cell_budget, "explicit", std::nullopt};
    if (!seen.contains("--cell-budget")) {
        if (rank == 0)
            budget = resolve_cell_budget(std::nullopt, thickness_levels_min.has_value());
        // Never enter a collective grid build with different rank-local budgets.
        // Zero is reserved for a probe error, reported by rank zero below.
        options.cell_budget = budget ? budget.value().value : 0;
#ifdef CHIPCAE_ENABLE_MPI
        MPI_Bcast(&options.cell_budget, 1, MPI_INT64_T, 0, MPI_COMM_WORLD);
#endif
        if (!budget)
            throw MeshFailure(budget.error());
        if (options.cell_budget == 0)
            return chipcae::ErrorCode::INPUT_INVALID;
    }
    event("load", 0, "Loading stack 0.2", events);
    auto stack = checked_io(load_stack(input, chipcae::data_path(CHIPCAE_PREVIEW_SCHEMA)));
    if (min_elems_per_layer)
        for (auto& layer : stack.layers)
            layer.n_elem_min = std::max(layer.n_elem_min, *min_elems_per_layer);
    for (const auto& warning : stack.warnings)
        std::cerr << warning << '\n';
    std::set<std::filesystem::path> sidecars;
    if (!polyset.empty())
        sidecars.insert(polyset);
    else
        for (const auto& layer : stack.layers)
            if (layer.copper && layer.copper->polygons)
                sidecars.insert(input.parent_path() / layer.copper->polygons->file);
    Polyset polygons;
    std::set<std::string> polygon_names;
    for (const auto& path : sidecars) {
        auto part = checked_io(read_polyset(path));
        if (polygons.dbu_m != 0 && polygons.dbu_m != part.dbu_m)
            throw std::runtime_error("polysets must use the same database unit");
        polygons.dbu_m = part.dbu_m;
        for (auto& layer : part.layers) {
            if (!polygon_names.insert(layer.name).second)
                throw std::runtime_error("duplicate polyset layer name: " + layer.name);
            polygons.layers.push_back(std::move(layer));
        }
    }
    if (stack.outline.polygon.empty() && polygon_names.contains("outline"))
        throw MeshFailure(
            {"outline.unsupported",
             "external polyset outline is not supported; use an inline outline polygon"});
    auto bounding_stack = stack;
    bounding_stack.outline.polygon.clear();
    event("mesh", 0.3, "Building tensor grid", events);
    const auto process = [&](HexMeshArrays& mesh, const std::filesystem::path& output_stem) {
        std::vector<Local> divisions;
        if (report_layer_kz)
            divisions = checked(layer_divisions(stack, mesh));
        auto region_planes = checked(cut::region_cut_planes(stack, mesh));
        auto cut = checked(
            nonconvex_outline
                ? cut::detail::apply_outline_cut_general(mesh, stack.outline, {}, region_planes)
                : cut::apply_outline_cut(mesh, stack.outline, {}, region_planes));
        if (report_layer_kz && rank == 0) {
            std::ostringstream diagnostic;
            // The launcher can insert this write after another rank's partial log line.
            // Keep the separator and the complete diagnostic in the same write.
            if (options.ranks > 1)
                diagnostic << '\n';
            diagnostic << "layer_kz kz_min=" << options.kz_min << " nz=" << mesh.axes[2].size() - 1
                       << " cell_count=" << mesh.hex.size() / 8;
            for (std::size_t i = 0; i < divisions.size(); ++i)
                diagnostic << ' ' << stack.layers[i].name << '=' << divisions[i];
            diagnostic << '\n';
            std::cerr << diagnostic.str();
        }
        event("write", 0.8, "Writing VTKHDF", events);
        auto files = checked_io(
            write_vtkhdf(output_stem, mesh, cut ? &*cut : nullptr, chipcae::Communicator::world()));
        int rename_failed = 0;
        if (rank == 0 && !surface.empty()) {
            try {
                if (!same_path(surface, files.embedded_boundary))
                    std::filesystem::rename(files.embedded_boundary, surface);
            } catch (const std::exception& error) {
                std::cerr << error.what() << '\n';
                rename_failed = 1;
            }
        }
#ifdef CHIPCAE_ENABLE_MPI
        MPI_Bcast(&rename_failed, 1, MPI_INT, 0, MPI_COMM_WORLD);
#endif
        if (rename_failed)
            throw std::runtime_error("could not move embedded boundary to requested surface path");
        // Only production contributes the success event; auxiliaries leave no mesh references.
        if (output_stem != stem)
            return std::string{};
        const auto& report = mesh.grid_report;
        const auto& coarse = report.level_axes.front();
        const auto summary = digest(mesh);
        std::ostringstream effective;
        effective << std::setprecision(17) << "{\"grid\":" << quote(files.grid.string())
                  << ",\"max_ratio\":" << options.max_ratio << ",\"n0\":"
                  << quote(std::to_string(coarse[0].size() - 1) + "x" +
                           std::to_string(coarse[1].size() - 1))
                  << ",\"nx0\":" << summary.nx0 << ",\"ny0\":" << summary.ny0
                  << ",\"L\":" << summary.levels << ",\"padded_cells\":" << summary.padded_cells
                  << ",\"void_cells\":" << summary.void_cells << ",\"nz\":" << summary.nz
                  << ",\"node_count\":" << summary.nodes << ",\"cell_count\":" << summary.cells
                  << ",\"cut_cell_count\":" << (cut ? cut->cut_elem.size() : 0)
                  << ",\"mesh_sha256\":" << quote(summary.sha256)
                  << ",\"cell_budget\":" << options.cell_budget << ",\"min_elems_per_layer\":"
                  << (min_elems_per_layer ? std::to_string(*min_elems_per_layer) : "null");
        if (report_layer_kz) {
            effective << ",\"kz_min\":" << options.kz_min << ",\"layer_kz\":{";
            for (std::size_t i = 0; i < divisions.size(); ++i) {
                if (i)
                    effective << ',';
                effective << quote(stack.layers[i].name) << ':' << divisions[i];
            }
            effective << '}';
        }
        effective << ",\"copper_area_m2\":{";
        std::ostringstream copper_areas, opening_areas;
        copper_areas << std::setprecision(17);
        opening_areas << std::setprecision(17);
        bool first_copper = true, first_opening = true;
        for (std::size_t li = 0; li < stack.layers.size(); ++li) {
            const auto& layer = stack.layers[li];
            if (!layer.copper)
                continue;
            auto [background_area, raster_area] = copper_column_areas(mesh, li);
            chipcae::Real polygon_area = 0;
            if (layer.copper->fraction) {
                // A shared constant-field reduction keeps both values bitwise identical.
                polygon_area = raster_area = *layer.copper->fraction * background_area;
            } else if (layer.copper->polygons) {
                const auto source = std::find_if(
                    polygons.layers.begin(), polygons.layers.end(), [&](const auto& p) {
                        return p.name == layer.copper->polygons->layer;
                    });
                polygon_area = copper_union_area_m2(*source, polygons.dbu_m);
            }
            const bool opening = layer.copper->role == "opening";
            auto& areas = opening ? opening_areas : copper_areas;
            auto& first = opening ? first_opening : first_copper;
            if (!first)
                areas << ',';
            first = false;
            areas << quote(layer.name) << ":{\"polygons\":" << polygon_area
                  << ",\"raster\":" << raster_area << '}';
        }
        effective << copper_areas.str() << '}';
        if (!first_opening)
            effective << ",\"opening_area_m2\":{" << opening_areas.str() << '}';
        return effective.str();
    };
    const auto log_budget = [&] {
        if (rank != 0)
            return;
        const auto& resolved = budget.value();
        std::ostringstream log;
        log << "cell_budget: value=" << resolved.value << " source=" << resolved.source
            << " available_bytes="
            << (resolved.available_bytes ? std::to_string(*resolved.available_bytes) : "unknown")
            << '\n';
        if (thickness_levels_min && resolved.source == "floor")
            log << "thickness-levels: fixed base budget for machine-independent refinement\n";
        std::cerr << log.str();
    };
    std::ostringstream effective;
    if (thickness_levels_min) {
        std::string production_summary;
        const ThicknessLevelVisitor visitor = [&](const ThicknessLevelReport& level,
                                                  HexMeshArrays& mesh) -> Expected<bool> {
            auto summary = process(mesh, level_stems[static_cast<std::size_t>(level.level)]);
            if (level.level == 1)
                production_summary = std::move(summary);
            return true;
        };
        const auto report = checked(
            sidecars.empty()
                ? for_each_thickness_level(bounding_stack, options, *thickness_levels_min, visitor)
                : for_each_thickness_level(
                      bounding_stack, options, *thickness_levels_min, polygons, visitor));
        log_budget();
        effective << production_summary << ",\"thickness_levels\":[";
        for (std::size_t i = 0; i < report.levels.size(); ++i) {
            if (i)
                effective << ',';
            effective << '[';
            const auto& kz = report.levels[i].kz;
            for (std::size_t j = 0; j < kz.size(); ++j) {
                if (j)
                    effective << ',';
                effective << kz[j];
            }
            effective << ']';
        }
        const auto cells = report.levels[1].cells;
        const auto ratio = cells == 0 ? 0 : static_cast<chipcae::Real>(report.total_cells) / cells;
        effective << "],\"cost_ratio\":" << ratio;
    } else {
        auto built = sidecars.empty() ? build_tensor_grid(bounding_stack, options)
                                      : build_tensor_grid(bounding_stack, options, polygons);
        log_budget();
        auto mesh = checked(std::move(built));
        effective << process(mesh, stem);
    }
    effective << '}';
    event("success", 1, effective.str(), events);
    return 0;
}
#endif
} // namespace
int main(int argc, char** argv) {
    if (argc == 2) {
        std::string arg = argv[1];
        if (arg == "--help" || arg == "-h") {
            event("help",
                  1,
                  "chipcae-preview <stack.json> [--polyset f] [--nx N --ny N] "
                  "[--levels N] [--max-ratio R] [--cell-budget B] [--coarse-eq-cap N] "
                  "[--min-elems-per-layer M] [--kz-min N] [--nonconvex-outline] "
                  "-o <stem|out.vtkhdf> [--surface <exact-eb-file>] [--events-file <path>] "
                  "[--thickness-levels KZMIN] "
                  "(--polyset overrides meshing sidecars; levels=0 is automatic)");
            return 0;
        }
        if (arg == "--version" || arg == "-v") {
            event("version", 1, std::string(chipcae::version_string()));
            return 0;
        }
    }
#ifdef CHIPCAE_PREVIEW_ENABLED
#ifdef CHIPCAE_ENABLE_MPI
    MPI_Init(&argc, &argv);
#endif
    int code = 0;
    int rank = 0;
#ifdef CHIPCAE_ENABLE_MPI
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
#endif
    std::ofstream events_file;
    std::ostream* events = nullptr;
    try {
        std::string initialization_error;
        int events_open_failed = 0;
        try {
            std::optional<std::string> events_path;
            // Path values may look like options, but a missing numeric value must not
            // hide a later event option. Leave argument errors to run() for mirroring.
            // Validate the whole event option before opening (and truncating) anything.
            for (int i = 1; i < argc; ++i) {
                const std::string arg = argv[i];
                if (arg == "--events-file") {
                    if (events_path)
                        throw std::runtime_error("duplicate option: --events-file");
                    if (++i == argc || std::string(argv[i]).empty())
                        throw std::runtime_error("missing value for --events-file");
                    events_path = argv[i];
                } else if (arg == "-o" || arg == "--surface" || arg == "--polyset") {
                    if (i + 1 < argc)
                        ++i;
                } else if (arg == "--nx" || arg == "--ny" || arg == "--levels" ||
                           arg == "--max-ratio" || arg == "--cell-budget" ||
                           arg == "--min-elems-per-layer" || arg == "--coarse-eq-cap" ||
                           arg == "--thickness-levels") {
                    if (i + 1 < argc && argv[i + 1][0] != '\0' && argv[i + 1][0] != '-')
                        ++i;
                }
            }
            if (rank == 0 && events_path) {
                events_file.open(*events_path, std::ios::binary | std::ios::trunc);
                if (!events_file) {
                    events_open_failed = 1;
                    throw std::runtime_error(
                        "events file: " +
                        std::error_code(errno, std::generic_category()).message());
                }
                events = &events_file;
            }
        } catch (const std::exception& error) {
            initialization_error = error.what();
        }
#ifdef CHIPCAE_ENABLE_MPI
        // A rank-zero open failure must reach every rank before run()'s collectives.
        MPI_Bcast(&events_open_failed, 1, MPI_INT, 0, MPI_COMM_WORLD);
        int error_size = static_cast<int>(initialization_error.size());
        MPI_Bcast(&error_size, 1, MPI_INT, 0, MPI_COMM_WORLD);
        initialization_error.resize(static_cast<std::size_t>(error_size));
        MPI_Bcast(initialization_error.data(), error_size, MPI_CHAR, 0, MPI_COMM_WORLD);
#endif
        if (!initialization_error.empty() && (!events_open_failed || rank == 0))
            throw std::runtime_error(initialization_error);
        if (events_open_failed) {
            // Only rank zero reports its open failure; peers still close and finalize.
            code = chipcae::ErrorCode::INTERNAL;
        } else {
#ifdef CHIPCAE_ENABLE_KOKKOS
            // stderr is part of the CLI protocol. Runtime tuning hints must not
            // precede the command's exact diagnostics or legacy output.
            Kokkos::ScopeGuard guard(Kokkos::InitializationSettings{}.set_disable_warnings(true));
#endif
            code = run(argc, argv, events, rank);
        }
    } catch (const MeshFailure& error) {
        std::cerr << error.what() << '\n';
        event("error", 1, error.what(), events);
        code = exit_code(error.error);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        event("error", 1, error.what(), events);
        code = chipcae::ErrorCode::INTERNAL;
    }
    // Do not throw from event(): rank zero may be about to enter a mesh collective.
    // Check write/flush/close failures together once all ranks have left run().
    int events_failed = 0;
    if (events_file.is_open()) {
        events_file.close();
        events_failed = events_file.fail() ? 1 : 0;
    }
#ifdef CHIPCAE_ENABLE_MPI
    MPI_Bcast(&events_failed, 1, MPI_INT, 0, MPI_COMM_WORLD);
#endif
    if (events_failed) {
        const std::string message = "events file: write or close failed";
        std::cerr << message << '\n';
        event("error", 1, message);
        code = chipcae::ErrorCode::INTERNAL;
    }
#ifdef CHIPCAE_ENABLE_MPI
    MPI_Finalize();
#endif
    return code;
#else
    std::cerr << "preview requires JSONCONS and HDF5 support\n";
    event("error", 1, "preview requires JSONCONS and HDF5 support");
    return chipcae::ErrorCode::NOT_IMPLEMENTED;
#endif
}
