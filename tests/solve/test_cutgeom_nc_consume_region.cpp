// The adapter mode exercises private material lookup and a small thermal region solve.
#ifdef CHIPCAE_REGION_THERMAL_MAPPING_TEST
#include "../../apps/chipcae-solve/src/fvm_pipeline.cpp"

#include <hdf5.h>
#include <iostream>

int mapping_tests() {
    using namespace chipcae;
    using namespace chipcae::solve;
    RunInputs inputs;
    mesh::Layer layer;
    layer.name = "lid";
    layer.material = "layer_material";
    mesh::Inclusion region;
    region.name = "island";
    region.material = "region_material";
    layer.regions.push_back(region);
    inputs.stack.layers.push_back(layer);
    mesh::HexMeshArrays arrays;
    arrays.attr_table.entries.push_back({"lid", "", 7, 1});
    solvers::fvm::FvGrid grid;
    grid.cv_volume = {1};
    grid.cv_attribute = {1};
    fv::ThermalResult thermal;
    thermal.T_cell = {320};
    auto resolve = [&](bool elastic) {
        if (elastic)
            (void)to_elastic_problem(inputs, grid, &thermal, arrays, {0});
        else
            (void)thermal_problem(inputs, arrays, grid, {0});
    };
    for (const bool elastic : {false, true}) {
        for (const bool region_record : {false, true}) {
            arrays.attr_table.entries[0].region = region_record ? "island" : "";
            const std::string name = region_record ? "region_material" : "layer_material";
            // Both absent-ID and absent-library paths must retain the stack name.
            for (const bool missing_id : {true, false}) {
                // Missing-ID coverage must also reject recovery from a valid library entry.
                if (missing_id)
                    inputs.materials[name].k = 2;
                else
                    inputs.materials.erase(name);
                arrays.attr_table.materials.clear();
                if (!missing_id)
                    arrays.attr_table.materials.emplace(name, 7);
                try {
                    resolve(elastic);
                    std::cerr << "missing material was accepted\n";
                    return 1;
                } catch (const InputError& error) {
                    if (error.code != ErrorCode::MATERIAL_MAPPING_MISSING ||
                        std::string(error.what()) != "material mapping missing: " + name) {
                        std::cerr << error.code << ": " << error.what() << '\n';
                        return 1;
                    }
                }
            }
        }
        // Missing IDs with unnamed stack materials must identify the referenced record.
        const auto named_layer = inputs.stack.layers[0];
        inputs.stack.layers[0].material.clear();
        inputs.stack.layers[0].regions[0].material.clear();
        arrays.attr_table.materials.clear();
        for (const bool region_record : {false, true}) {
            arrays.attr_table.entries[0].region = region_record ? "island" : "";
            const std::string context = region_record ? "lid/island" : "lid";
            try {
                resolve(elastic);
                std::cerr << "missing unnamed material was accepted\n";
                return 1;
            } catch (const InputError& error) {
                if (error.code != ErrorCode::MATERIAL_MAPPING_MISSING ||
                    std::string(error.what()) != "material mapping missing: " + context) {
                    std::cerr << error.code << ": " << error.what() << '\n';
                    return 1;
                }
            }
        }
        // An unused void/unknown material must never be queried.
        auto& material = inputs.materials["region_material"];
        material.E = 25e9;
        material.nu = .3;
        material.alpha = 2e-5;
        material.k = 2;
        arrays.attr_table.materials = {{"", 8}, {"region_material", 7}, {"unused", 9}};
        const auto problem = thermal_problem(inputs, arrays, grid, {0});
        if (problem.k.size() != 1 || std::abs(problem.k[0][0] - 2) > 1e-12)
            return 1;
        const auto mechanical = to_elastic_problem(inputs, grid, &thermal, arrays, {0});
        if (mechanical.C.size() != 1 || mechanical.alpha.size() != 1 ||
            std::abs(mechanical.C[0][0] - 3.3653846153846153e10) > 1e-12 * 3.3653846153846153e10 ||
            std::abs(mechanical.alpha[0][0] - 2e-5) > 1e-12)
            return 1;
        // A referenced void name is invalid even if an empty-name library entry exists.
        arrays.attr_table.materials = {{"", 7}};
        for (const bool empty_library_entry : {false, true}) {
            if (empty_library_entry)
                inputs.materials[""].k = 2;
            try {
                resolve(elastic);
                std::cerr << "referenced empty material name was accepted\n";
                return 1;
            } catch (const InputError& error) {
                if (error.code != ErrorCode::MATERIAL_MAPPING_MISSING ||
                    std::string(error.what()) != "material mapping missing: lid/island") {
                    std::cerr << error.code << ": " << error.what() << '\n';
                    return 1;
                }
            }
        }
        inputs.stack.layers[0] = named_layer;
    }
    std::cout << "PASS thermal/elastic named layer/region missing-ID/library, unused and "
                 "empty-material lookup\n";
    return 0;
}

int thermal_region_test() {
    using namespace chipcae::solve;
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("region-thermal-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{directory};
    auto write = [&](const std::string& name, const std::string& contents) {
        std::ofstream file(directory / name);
        file << contents;
        if (!file)
            throw std::runtime_error("could not write thermal region test input");
    };
    write("stack.json", R"({"id":"thermal-region","unit":"m",
        "outline":{"box":[0,0,0.02,0.02]},"symmetry":"none","package_type":"FCBGA","layers":[
        {"name":"lid","kind":"Explicit","thickness":0.0005,"n_elem_min":1,"grading":1,
         "regions":[{"name":"island","body":"island","material":"solid",
          "footprint":{"box":[0.002,0.002,0.018,0.018],
                       "polygon":[[0.002,0.002],[0.018,0.002],[0.018,0.018],[0.002,0.018]]}}]}]})");
    write("materials.json", R"({"schema":"chipcae.material_library/1","materials":[
        {"id":"solid","schema_version":"1","unit_system":"SI","model":"thermo_elastic",
         "density":2000,"conductivity":2,
         "elastic":{"symmetry":"isotropic","table":{"temperatures":[300],
             "columns":{"E":[25000000000],"nu":[0.3]},
             "interpolation":"constant","extrapolation":"clamp"}},
         "thermal_expansion":{"symmetry":"isotropic","cte_type":"tangent",
             "stress_free_temperature":300,"table":{"temperatures":[300],
                 "columns":{"alpha":[0.00002]},
                 "interpolation":"constant","extrapolation":"clamp"}},
         "provenance":{"source_type":"illustrative","confidence":"illustrative"}}]})");
    write("case.json", R"({"schema":"chipcae.case/1.0","stack":{"ref":"stack.json"},
        "materials":{"ref":"materials.json"},
        "mesh":{"type":"aligned_cartesian_cut","nx":2,"ny":2,"levels":1,
                "min_elems_per_layer":1,"max_ratio":10},
        "physics":[{"id":"thermal","solver":"fvm.conduction","mode":"steady"}],
        "loads":[{"type":"fixed_temperature","target":"face:zmin","T":300}],
        "solver":{"linear":{"preconditioner":"jacobi","rtol":1e-12}},
        "output":{"format":"vtkhdf","fields":["T","U","volume"]}})");
    write("profile.json", R"({"schema":"chipcae.run_profile/1.0","ranks":1,
                              "backend":"cpu","gpus":0})");
    const auto original = jsoncons::json::parse(file_bytes(directory / "case.json"));
    // A heated conduction-only case must never publish a solid residual or displacement.
    // Retain both JSON and YAML solid requests to catch an overbroad dispatch guard.
    for (const bool mechanical : {false, true}) {
        auto source = original;
        source["loads"][0]["T"] = mechanical ? 300 : 320;
        source["constraints"] = jsoncons::json::parse(R"({"rigid":"3-2-1"})");
        if (mechanical)
            source["physics"].push_back(jsoncons::json::parse(
                R"({"id":"mech","solver":"fvm.solid","temp_from":"thermal","T_ref":300})"));
        write("case.json", source.to_string());
        const std::string yaml =
            "schema: chipcae.case/1.0\nstack: {ref: stack.json}\n"
            "materials: {ref: materials.json}\n"
            "mesh: {type: aligned_cartesian_cut, nx: 2, ny: 2, levels: 1, "
            "min_elems_per_layer: 1, max_ratio: 10}\n"
            "physics:\n  - {id: thermal, solver: fvm.conduction, mode: steady}\n" +
            std::string(mechanical ? "  - {id: mech, solver: fvm.solid, temp_from: thermal, "
                                     "T_ref: 300}\n"
                                   : "") +
            "loads: [{type: fixed_temperature, target: 'face:zmin', T: " +
            std::string(mechanical ? "300" : "320") +
            "}]\nsolver: {linear: {preconditioner: jacobi, rtol: 1e-12}}\n"
            "constraints: {rigid: 3-2-1}\n"
            "output: {format: vtkhdf, fields: [T, U, volume]}\n";
        write("case.yaml", yaml);
        for (const auto* format : {"json", "yaml"}) {
            auto inputs = load_inputs(
                directory / (std::string("case.") + format), directory / "profile.json", 1);
            const auto output =
                directory / (std::string(mechanical ? "solid-" : "thermal-") + format);
            if (run_fvm(inputs, output) != 0 ||
                !std::filesystem::is_regular_file(output / "manifest.json"))
                return 1;
            bool thermal_event = false, solid_event = false;
            for (const auto& event :
                 chipcae::io::EventLogReader(output / "events.bin").read_from(0)) {
                if (const auto* batch = std::get_if<chipcae::io::ResidualBatch>(&event.payload))
                    for (const auto& point : batch->points) {
                        thermal_event |= point.solver == "fvm.conduction";
                        solid_event |= point.solver == "fvm.solid";
                    }
                if (!mechanical)
                    if (const auto* line = std::get_if<chipcae::io::LogLine>(&event.payload))
                        if (line->message.starts_with("FVM_ELASTIC ") ||
                            line->message.starts_with("FVM_LINEAR {\"field\":\"elastic\""))
                            throw std::runtime_error("conduction-only run published elastic log");
            }
            if (!thermal_event || solid_event != mechanical)
                throw std::runtime_error("FVM residuals do not match requested physics");
            struct HdfHandle {
                hid_t id;
                herr_t (*close)(hid_t);
                ~HdfHandle() {
                    if (id >= 0)
                        close(id);
                }
            };
            HdfHandle file{
                H5Fopen((output / "out/step-0.vtkhdf").c_str(), H5F_ACC_RDONLY, H5P_DEFAULT),
                H5Fclose};
            if (file.id < 0)
                throw std::runtime_error("missing FVM result file");
            std::size_t samples = 0;
            for (const auto* partition : {"hex", "cut", "eb_surface"}) {
                const std::string group = std::string("VTKHDF/") + partition;
                if (H5Lexists(file.id, group.c_str(), H5P_DEFAULT) <= 0)
                    continue;
                for (const auto* field : {"T", "U"}) {
                    HdfHandle dataset{
                        H5Dopen2(file.id, (group + "/PointData/" + field).c_str(), H5P_DEFAULT),
                        H5Dclose};
                    if (dataset.id < 0)
                        throw std::runtime_error("missing FVM temperature/displacement field");
                    HdfHandle space{H5Dget_space(dataset.id), H5Sclose};
                    const auto size = H5Sget_simple_extent_npoints(space.id);
                    if (size < 0)
                        throw std::runtime_error("invalid FVM result shape");
                    std::vector<double> values(static_cast<std::size_t>(size));
                    if (size > 0 && H5Dread(dataset.id,
                                            H5T_NATIVE_DOUBLE,
                                            H5S_ALL,
                                            H5S_ALL,
                                            H5P_DEFAULT,
                                            values.data()) < 0)
                        throw std::runtime_error("could not read FVM result field");
                    const double expected = field[0] == 'U' ? 0 : mechanical ? 300 : 320;
                    for (const auto value : values)
                        if (!std::isfinite(value) || std::abs(value - expected) > 1e-10)
                            throw std::runtime_error("incorrect FVM temperature/displacement");
                    samples += values.size();
                }
            }
            if (samples == 0)
                throw std::runtime_error("empty FVM result fields");
            std::cout << "PASS " << format << (mechanical ? " coupled solid" : " pure conduction")
                      << " void-layer polygon region rc=0 and requested-physics outputs\n";
        }
    }
    return 0;
}

int main() {
    chipcae::solve::PetscSession petsc;
    int failures = 0;
    for (const auto test : {mapping_tests, thermal_region_test}) {
        try {
            failures += test();
        } catch (const std::exception& error) {
            std::cerr << "FAIL region material regression: " << error.what() << '\n';
            ++failures;
        }
    }
    return failures == 0 ? 0 : 1;
}
#else
// Region consumer acceptance: catches dropped unions, incorrect body dispatch,
// internal caps and per-piece rather than union volume accounting.
#include "../../apps/chipcae-solve/src/kokkos_session.hpp"
#include "chipcae/mesh/background/tensor_grid.hpp"
#include "chipcae/mesh/cut/detail/convex_pieces.hpp"
#include "chipcae/mesh/cut/detail/outline_nonconvex.hpp"
#include "chipcae/mesh/cut/region_cut.hpp"
#include "chipcae/solve/case_loader.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <jsoncons/json.hpp>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
using namespace chipcae;
using namespace chipcae::mesh;
using namespace chipcae::mesh::cut;
using Json = jsoncons::json;
using P2 = std::array<Real, 2>;
using P3 = std::array<Real, 3>;
using Ring = std::vector<P2>;
void check(bool ok, const std::string& context) {
    if (!ok)
        throw std::runtime_error(context);
}
void near(Real actual, Real expected, Real relative, const std::string& context) {
    std::ostringstream message;
    message << std::setprecision(17) << context << ": actual=" << actual
            << " expected=" << expected;
    check(std::isfinite(actual) && expected > 0 &&
              std::abs(actual - expected) <= relative * expected,
          message.str());
}
template <class T>
T value(Expected<T> result, const std::string& context) {
    if (!result)
        throw std::runtime_error(context + ": " + result.error().path + ": " +
                                 result.error().reason);
    return std::move(result.value());
}
Json read(const std::filesystem::path& path) {
    std::ifstream input(path);
    check(input.good(), "missing fixture: " + path.string());
    return Json::parse(input);
}
Real number(const Json& v) {
    Real result;
    if (v.is_string()) {
        const auto text = v.as<std::string>();
        std::size_t used = 0;
        result = std::stod(text, &used);
        check(used == text.size(), "malformed decimal: " + text);
    } else {
        check(v.is_number(), "fixture must contain a number or decimal string");
        result = v.as<Real>();
    }
    check(std::isfinite(result), "nonfinite fixture number");
    return result;
}
P3 point(const std::vector<Real>& xyz, std::size_t i) {
    return {xyz.at(3 * i), xyz.at(3 * i + 1), xyz.at(3 * i + 2)};
}
P3 difference(P3 a, P3 b) {
    for (int d = 0; d < 3; ++d)
        a[d] -= b[d];
    return a;
}
Real dot(P3 a, P3 b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Real norm(P3 a) {
    return std::sqrt(dot(a, a));
}
struct Box {
    P3 lo, h;
    Real volume() const { return h[0] * h[1] * h[2]; }
    P3 physical(const std::array<std::vector<Real>, 3>& xi, std::size_t q) const {
        return {lo[0] + h[0] * xi[0].at(q), lo[1] + h[1] * xi[1].at(q), lo[2] + h[2] * xi[2].at(q)};
    }
};
Box bounds(const HexMeshArrays& m, std::size_t e) {
    const auto lo = point(m.vertices, m.hex.at(8 * e));
    return {lo, difference(point(m.vertices, m.hex.at(8 * e + 6)), lo)};
}
Real segment_distance(P2 p, P2 a, P2 b) {
    const Real dx = b[0] - a[0], dy = b[1] - a[1], length2 = dx * dx + dy * dy;
    const Real t =
        length2 > 0 ? std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length2, 0., 1.) : 0;
    return std::hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy);
}
struct Fixture {
    Json input, expected;
    Ring ring;
    struct Cap {
        Plane plane;
        std::vector<Plane> piece;
    };
    std::vector<Cap> internal_caps;
    P3 lo{}, hi{};
    int nx = 8, ny = 8, nz = 1;
    explicit Fixture(const std::filesystem::path& directory)
        : input(read(directory / "input.json")), expected(read(directory / "expected.json")) {
        for (const auto& p : input.at("outline").array_range()) {
            check(p.size() == 2, "fixture outline coordinate dimension");
            ring.push_back({number(p.at(0)), number(p.at(1))});
        }
        check(ring.size() >= 3, "fixture outline has fewer than three vertices");
        for (int d = 0; d < 3; ++d) {
            lo[d] = number(input.at("mesh_box").at(0).at(d));
            hi[d] = number(input.at("mesh_box").at(1).at(d));
            check(hi[d] > lo[d], "fixture mesh box must be positive");
        }
        if (input.contains("grid")) {
            nx = input.at("grid").at("nx").as<int>();
            ny = input.at("grid").at("ny").as<int>();
            nz = input.at("grid").at("nz").as<int>();
        }
    }
    Footprint outline() const { return {{lo[0], lo[1], hi[0], hi[1]}, ring}; }
    CutOptions options() const {
        const auto& o = input.at("options");
        CutOptions options;
        options.export_polyhedra = o.at("export_polyhedra").as<bool>();
        options.keep_void = o.at("keep_void").as<bool>();
        options.quad_degree = o.at("quad_degree").as<int>();
        options.small_sub_vf = number(o.at("small_sub_vf"));
        return options;
    }
    StackModel stack() const {
        StackModel s;
        s.id = "region-fixture-consumer";
        s.unit = "m";
        s.outline = {{lo[0], lo[1], hi[0], hi[1]}, {}};
        check(std::abs(lo[2]) < 1e-30, "stack construction requires z origin zero");
        Layer layer;
        layer.name = "void-lid";
        layer.kind = "Explicit";
        layer.thickness = hi[2] - lo[2];
        layer.n_elem_min = nz;
        layer.grading = 1;
        Inclusion region;
        region.name = "fixture-region";
        region.body = "fixture-body";
        region.material = "synthetic";
        region.footprint = outline();
        layer.regions = {region};
        s.layers = {layer};
        return s;
    }
    HexMeshArrays background() const {
        GridOptions o;
        o.nx = nx;
        o.ny = ny;
        o.levels = 1;
        o.max_ratio = 100;
        // Register the real body on the complete fixture mesh_box. Region
        // extraction below receives the original polygon, as does the cutter
        // through its returned CutGeometry. This isolates the consumer contract
        // from tensor_grid's polygon-spacing and cell-ownership policy.
        auto background_stack = stack();
        background_stack.layers[0].regions[0].footprint.polygon.clear();
        auto mesh = value(build_tensor_grid(background_stack, o), "fixture region background");
        check(mesh.elem_gid.size() == static_cast<std::size_t>(nx * ny * nz),
              "fixture grid dimensions");
        return mesh;
    }
    // A decomposition endpoint can also be an exterior endpoint. Only reject
    // samples that cannot match any exterior segment with the outward normal.
    bool exterior(P3 p, P3 n) const {
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const auto a = ring[i], b = ring[(i + 1) % ring.size()];
            P3 outward{b[1] - a[1], a[0] - b[0], 0};
            const Real length = norm(outward);
            if (!(length > 0))
                continue;
            for (auto& v : outward)
                v /= length;
            if (segment_distance({p[0], p[1]}, a, b) <= 1e-14 &&
                norm(difference(outward, n)) <= 1e-12)
                return true;
        }
        return false;
    }
    bool internal(P3 p) const {
        const Real tolerance =
            32 * std::numeric_limits<Real>::epsilon() * std::hypot(hi[0] - lo[0], hi[1] - lo[1]);
        for (const auto& cap : internal_caps) {
            if (std::abs(dot(cap.plane.n, p) - cap.plane.d) > tolerance)
                continue;
            if (std::all_of(cap.piece.begin(), cap.piece.end(), [&](const Plane& plane) {
                    return dot(plane.n, p) - plane.d <= tolerance;
                }))
                return true;
        }
        return false;
    }
};
struct Bits {
    std::vector<std::uint64_t> words;
    template <class T>
        requires std::is_arithmetic_v<T>
    void add(T v) {
        if constexpr (std::is_floating_point_v<T>) {
            words.push_back(std::bit_cast<std::uint64_t>(v));
        } else
            words.push_back(static_cast<std::uint64_t>(v));
    }
    void add(const std::string& s) {
        add(s.size());
        for (unsigned char c : s)
            add(c);
    }
    template <class T, std::size_t N>
    void add(const std::array<T, N>& a) {
        for (const auto& v : a)
            add(v);
    }
    template <class T>
    void add(const std::vector<T>& a) {
        add(a.size());
        for (const auto& v : a)
            add(v);
    }
    template <class K, class V>
    void add(const std::map<K, V>& a) {
        add(a.size());
        for (const auto& [k, v] : a) {
            add(k);
            add(v);
        }
    }
    void add(const AttributeRecord& a) {
        add(a.layer);
        add(a.region);
        add(a.material);
        add(a.body);
    }
    void add(const BodyLevelSet& a) {
        add(a.body);
        add(a.phi);
    }
    void add(const SnapReport& a) {
        add(a.axis);
        add(a.from);
        add(a.to);
        add(a.displacement);
    }
    void add(const HexMeshArrays::InterfaceReport& a) {
        add(a.name);
        add(a.side_a_bodies);
        add(a.side_b_bodies);
        add(a.aligned_faces);
        add(a.cut_faces);
        add(a.aligned_area);
        add(a.cut_area);
    }
    void add(const AttributeTable& a) {
        add(a.layers);
        add(a.entries);
        add(a.references);
        add(a.materials);
        add(a.bodies);
        add(a.boundary_names);
    }
    void add(const HexMeshArrays::GridReport::CopperArea& a) {
        add(a.polygons);
        add(a.raster);
    }
    void add(const HexMeshArrays::GridReport& a) {
        add(a.levels);
        add(a.rule);
        add(a.N_L);
        add(a.auto_selected);
        add(a.padding);
        add(a.max_aspect_ratio);
        add(a.level_axes);
        add(a.column_ranks);
        add(a.warnings);
        add(a.partition_imbalance);
        add(a.void_cells);
        add(a.copper_area_m2);
    }
    void add(const HexMeshArrays& a) {
        add(a.vertices);
        add(a.hex);
        add(a.attribute);
        add(a.bdr_quad);
        add(a.bdr_attribute);
        add(a.elem_gid);
        add(a.node_gid);
        add(a.partitioning);
        add(a.node_layer);
        add(a.copper_layer_of_layer);
        add(a.copper_phi);
        add(a.node_column);
        add(a.attr_frame);
        add(a.nodes);
        add(a.internal_interfaces);
        add(a.order);
        add(a.preparation_report);
        add(a.grid_report);
        add(a.attr_table);
        add(a.face_sets);
        add(a.pending_cut);
        add(a.snapped);
        add(a.axes);
    }
    void add(const CutPolyhedra& a) {
        add(a.points);
        add(a.point_xi);
        add(a.point_parent_elem);
        add(a.face_conn);
        add(a.face_off);
        add(a.poly_faces);
        add(a.poly_off);
        add(a.parent_elem_gid);
        add(a.body);
        add(a.layer_id);
        add(a.material_id);
        add(a.cell_kind);
        add(a.volume);
        add(a.volfrac_ref);
    }
    void add(const CutLayerArrays& a) {
        add(a.polyhedra.has_value());
        if (a.polyhedra)
            add(*a.polyhedra);
        add(a.level_sets);
        add(a.cut_elem);
        add(a.sub_off);
        add(a.sub_attribute);
        add(a.sub_volfrac);
        add(a.vq_off);
        add(a.bq_off);
        add(a.vq_xi);
        add(a.bq_xi);
        add(a.bq_n);
        add(a.vq_w);
        add(a.bq_w);
        add(a.bq_bdr_attr);
        add(a.gp_elem_gid);
        add(a.gp_face);
        add(a.gp_face_gid);
        add(a.gp_face_minus);
        add(a.gp_face_plus);
        add(a.gp_owner_rank);
        add(a.face_sets);
        add(a.eb_points);
        add(a.eb_xi);
        add(a.eb_normals);
        add(a.eb_parent_elem);
        add(a.sq_off);
        add(a.sq_side);
        add(a.sq_xi);
        add(a.sq_w);
        add(a.void_attribute);
        add(a.cut_elem_gid);
        add(a.void_elem);
        add(a.small_subs);
        add(a.exterior_area_vector);
    }
};
template <class T>
void exact(const T& a, const T& b, std::string_view context) {
    Bits x, y;
    x.add(a);
    y.add(b);
    check(x.words == y.words, std::string(context) + ": recursive bit patterns differ");
}

struct Output {
    HexMeshArrays mesh;
    CutLayerArrays cut;
};
CutGeometry geometry(Fixture& f, const HexMeshArrays& mesh) {
    auto g = value(region_cut_planes(f.stack(), mesh), "region_cut_planes");
    const auto body = mesh.attr_table.bodies.at("fixture-body");
    check(body != 0, "fixture uses actual registered numeric BodyId");
    f.internal_caps.clear();
    if (f.input.at("case").as<std::string>() == "chamfer_lid_octagon" ||
        f.input.at("case").as<std::string>() == "convex_split2") {
        check(g.unions.empty() && !g.planes.empty(), "convex region retains legacy planes");
        for (const auto& plane : g.planes)
            check(plane.body == body, "legacy plane targets registered region body");
        return g;
    }
    check(g.unions.size() == 1 && g.unions.front().body == body,
          "exactly one union targets actual registered BodyId");
    check(std::none_of(
              g.planes.begin(), g.planes.end(), [&](const Plane& p) { return p.body == body; }),
          "union body must not leak into legacy planes");
    const auto& u = g.unions.front();
    const auto decomposition = value(chipcae::mesh::cut::detail::convex_pieces(u.ring),
                                     "contract 1.0.3 region decomposition");
    std::cout << f.input.at("case").as<std::string>() << " union.body=" << body
              << " piece_count=" << u.pieces.size()
              << " decomposition_count=" << decomposition.pieces.size() << '\n';
    check(!u.pieces.empty() && u.pieces.size() == decomposition.pieces.size(),
          "contract 1.0.3 region union follows convex_pieces");
    check(u.internal.size() == u.pieces.size(), "union internal outer shape");
    for (std::size_t k = 0; k < u.pieces.size(); ++k) {
        check(!u.pieces[k].empty() && u.internal[k].size() == u.pieces[k].size(),
              "nonempty piece and matching internal flags");
        for (std::size_t j = 0; j < u.pieces[k].size(); ++j) {
            check(u.pieces[k][j].body == u.body,
                  "cutgeom-nc/1.0.3: piece plane body must equal union body; actual=" +
                      std::to_string(u.pieces[k][j].body) + " union.body=" + std::to_string(body));
            if (u.internal[k][j])
                f.internal_caps.push_back({u.pieces[k][j], u.pieces[k]});
        }
    }
    check(!f.internal_caps.empty(), "nonconvex fixture exercises returned internal caps");
    return g;
}
Output build(Fixture& f, CutOptions o) {
    auto mesh = f.background();
    const auto g = geometry(f, mesh);
    auto cut =
        value(chipcae::mesh::cut::detail::apply_outline_cut_general(mesh, f.stack().outline, o, g),
              "general region with unchanged CutGeometry");
    check(cut.has_value(), "fixture region must return cut arrays");
    return {std::move(mesh), std::move(*cut)};
}
std::size_t check_internal_sides(const Fixture& f, const Output& out) {
    const auto& c = out.cut;
    for (std::size_t row = 0; row < c.cut_elem.size(); ++row) {
        const auto box = bounds(out.mesh, static_cast<std::size_t>(c.cut_elem.at(row)));
        for (Local q = c.sq_off.at(row); q < c.sq_off.at(row + 1); ++q)
            if (f.internal(box.physical(c.sq_xi, q)))
                check(c.sq_side.at(q) != -1, "internal cap must not have side -1");
    }
    std::size_t internal_faces = 0;
    check(c.eb_parent_elem.size() % 3 == 0, "embedded output contains complete triangles");
    for (std::size_t triangle = 0; triangle < c.eb_parent_elem.size(); triangle += 3) {
        P3 center{};
        for (std::size_t vertex = triangle; vertex < triangle + 3; ++vertex)
            for (int d = 0; d < 3; ++d)
                center[d] += c.eb_points.at(3 * vertex + d) / 3;
        if (f.internal(center))
            ++internal_faces;
        // Retain the exterior-vertex sanity check independently of cap classification.
        for (std::size_t vertex = triangle; vertex < triangle + 3; ++vertex)
            check(f.exterior(point(c.eb_points, vertex), point(c.eb_normals, vertex)),
                  "embedded vertex must have an exterior outward normal");
    }
    check(internal_faces == f.expected.at("internal_side_minus1_faces").as<std::size_t>(),
          "decomposition-only embedded faces");
    return internal_faces;
}

Real invariants(const Fixture& f, const Output& out) {
    const auto& m = out.mesh;
    const auto& c = out.cut;
    check(!c.cut_elem.empty(), "fixture must exercise cut cells");
    check(c.sub_off.size() == c.cut_elem.size() + 1 && c.sq_off.size() == c.cut_elem.size() + 1,
          "cut-cell CSR shape");
    std::set<Local> cut_cells(c.cut_elem.begin(), c.cut_elem.end());
    check(cut_cells.size() == c.cut_elem.size(), "cut cells must be unique");
    std::set<Local> void_cells(c.void_elem.begin(), c.void_elem.end());
    long double volume = 0;
    long double embedded_area = 0;
    Real maximum_closure = 0;
    for (std::size_t e = 0; e < m.elem_gid.size(); ++e)
        if (!cut_cells.contains(static_cast<Local>(e)) &&
            !void_cells.contains(static_cast<Local>(e)))
            volume += bounds(m, e).volume();
    std::size_t internal_samples = 0, embedded_samples = 0;
    const auto internal_faces = check_internal_sides(f, out);
    for (std::size_t row = 0; row < c.cut_elem.size(); ++row) {
        const auto e = static_cast<std::size_t>(c.cut_elem.at(row));
        const auto box = bounds(m, e);
        for (Local sub = c.sub_off.at(row); sub < c.sub_off.at(row + 1); ++sub)
            volume += static_cast<long double>(box.volume()) * c.sub_volfrac.at(sub);
        struct Plane {
            P3 point, normal;
        };
        std::vector<Plane> planes;
        for (std::size_t i = 0; i < c.eb_parent_elem.size(); ++i) {
            if (c.eb_parent_elem[i] != static_cast<Local>(e))
                continue;
            auto n = point(c.eb_normals, i);
            const Real length = norm(n);
            check(length > 0, "embedded normal must be nonzero");
            for (auto& v : n)
                v /= length;
            planes.push_back({point(c.eb_points, i), n});
        }
        P3 area_vector{};
        Real face_area = 0;
        const Real plane_tol = 1e-12 * std::min({box.h[0], box.h[1], box.h[2]});
        for (Local q = c.sq_off.at(row); q < c.sq_off.at(row + 1); ++q) {
            const auto weight = c.sq_w.at(q);
            check(std::isfinite(weight) && weight >= 0, "finite positive face area weight");
            P3 normal{};
            const auto side = c.sq_side.at(q);
            if (side >= 0) {
                check(side < 6, "axial face side in [0,5]");
                normal[side / 2] = side % 2 ? 1 : -1;
            } else {
                check(side == -1, "embedded side must be -1");
                const auto p = box.physical(c.sq_xi, q);
                Real best = std::numeric_limits<Real>::infinity();
                for (const auto& plane : planes) {
                    const Real distance = std::abs(dot(plane.normal, difference(p, plane.point)));
                    if (distance < best) {
                        best = distance;
                        normal = plane.normal;
                    }
                }
                check(best <= plane_tol, "embedded sample has no outward EB triangle plane");
                ++embedded_samples;
                embedded_area += weight;
                if (!f.exterior(p, normal))
                    ++internal_samples;
            }
            face_area += weight;
            for (int d = 0; d < 3; ++d)
                area_vector[d] += normal[d] * weight;
        }
        std::ostringstream context;
        context << std::setprecision(17) << "FVM area-vector closure gid=" << m.elem_gid.at(e)
                << " residual=" << norm(area_vector) << " face_area=" << face_area;
        check(face_area > 0 && norm(area_vector) <= 1e-12 * face_area, context.str());
        maximum_closure = std::max(maximum_closure, norm(area_vector) / face_area);
    }
    check(embedded_samples > 0 && !c.eb_parent_elem.empty(),
          "retain genuine exterior embedded faces");
    const auto expected_internal = f.expected.at("internal_side_minus1_faces").as<std::size_t>();
    check(internal_samples == expected_internal, "decomposition-only embedded samples");
    near(static_cast<Real>(volume), number(f.expected.at("volume")), 1e-12, "fixture volume");
    near(static_cast<Real>(volume) / (f.hi[2] - f.lo[2]),
         number(f.expected.at("area")),
         1e-12,
         "fixture cross-section area");
    near(static_cast<Real>(embedded_area),
         number(f.expected.at("embedded_area")),
         1e-12,
         "fixture embedded area");
    std::cout << "volume=" << std::setprecision(17) << volume << " embedded area=" << embedded_area
              << " embedded area relative error="
              << std::abs(
                     static_cast<Real>(embedded_area) / number(f.expected.at("embedded_area")) - 1)
              << " embedded samples=" << embedded_samples
              << " decomposition faces=" << internal_faces
              << " max closure relative=" << maximum_closure << " volume relative error="
              << std::abs(static_cast<Real>(volume) / number(f.expected.at("volume")) - 1) << '\n';
    return std::abs(static_cast<Real>(volume) / number(f.expected.at("volume")) - 1);
}
void l1(const Fixture& f, const Output& out, Real threshold) {
    const auto& m = out.mesh;
    const auto& c = out.cut;
    const auto original = f.background();
    std::map<Index, P3> original_lo;
    for (std::size_t e = 0; e < original.elem_gid.size(); ++e)
        original_lo.emplace(original.elem_gid[e], bounds(original, e).lo);
    std::set<Index> matched;
    std::size_t corners = 0, strips = 0;
    Real maximum_fraction_error = 0;
    for (const auto& cell : f.expected.at("cut_cells").array_range()) {
        P3 target{};
        for (int d = 0; d < 3; ++d) {
            const int count = d == 0 ? f.nx : d == 1 ? f.ny : f.nz;
            target[d] = f.lo[d] + (f.hi[d] - f.lo[d]) * cell.at("cell").at(d).as<int>() / count;
        }
        bool found = false;
        for (std::size_t row = 0; row < c.cut_elem.size(); ++row) {
            const auto e = static_cast<std::size_t>(c.cut_elem[row]);
            const auto lo = bounds(m, e).lo;
            if (norm(difference(lo, target)) > 1e-14)
                continue;
            check(!found && matched.insert(m.elem_gid[e]).second,
                  "L1 unique coordinate and stable GID");
            found = true;
            check(norm(difference(original_lo.at(m.elem_gid[e]), lo)) < 1e-14,
                  "GID stable after compaction");
            check(c.sub_off[row + 1] - c.sub_off[row] == 1, "L1 union has one subcell");
            const Real expected = number(cell.at("sub_volfrac"));
            near(c.sub_volfrac.at(c.sub_off[row]), expected, 1e-10, "L1 fixture cell fraction");
            maximum_fraction_error = std::max(
                maximum_fraction_error, std::abs(c.sub_volfrac.at(c.sub_off[row]) / expected - 1));
            if (std::abs(expected - number(f.expected.at("corner_fraction"))) < 1e-14)
                ++corners;
            else {
                near(expected,
                     number(f.expected.at("strip_fraction")),
                     1e-10,
                     "L1 strip expectation");
                ++strips;
            }
        }
        check(found, "L1 expected cell disappeared after compaction");
    }
    check(corners == f.expected.at("corner_count").as<std::size_t>() &&
              strips == f.expected.at("strip_count").as<std::size_t>(),
          "L1 exact corner and strip counts");
    std::set<Local> small(c.small_subs.begin(), c.small_subs.end());
    check(small.size() == c.small_subs.size(), "small_subs IDs unique");
    for (const auto id : small)
        check(id >= 0 && static_cast<std::size_t>(id) < c.sub_volfrac.size(),
              "small_subs ID range");
    for (std::size_t sub = 0; sub < c.sub_volfrac.size(); ++sub)
        check(small.contains(static_cast<Local>(sub)) == (c.sub_volfrac[sub] < threshold),
              "each qualifying subcell once, each nonqualifying subcell zero times");
    const auto key = threshold > .00075 ? "0.001" : "0.0005";
    check(small.size() == f.expected.at("small_subs").at(key).as<std::size_t>(),
          "fixture small_subs count");
    std::cout << "L1 threshold=" << threshold << " small_subs=" << small.size()
              << " max fraction relative error=" << maximum_fraction_error << '\n';
}
// Empty CutGeometry must leave build_mesh on its uncut early-return path,
// reset a previously populated receiver, and also accept a null receiver.
void empty_region_geometry() {
    solve::RunInputs inputs;
    inputs.stack.id = "empty-region-geometry";
    inputs.stack.unit = "m";
    inputs.stack.outline.box = {0, 0, .02, .02};
    Layer layer;
    layer.name = "solid";
    layer.kind = "Explicit";
    layer.thickness = .001;
    layer.n_elem_min = 1;
    layer.grading = 1;
    layer.material = "synthetic";
    inputs.stack.layers = {layer};
    inputs.grid.nx = inputs.grid.ny = 2;
    inputs.grid.levels = 1;
    const auto background = value(build_tensor_grid(inputs.stack, inputs.grid), "empty background");
    const auto geometry = value(region_cut_planes(inputs.stack, background), "empty regions");
    check(geometry.planes.empty() && geometry.unions.empty(), "empty region CutGeometry");
    std::optional<CutLayerArrays> receiver{std::in_place};
    const auto actual = solve::build_mesh(inputs, &receiver);
    check(!receiver.has_value(), "uncut build_mesh resets cut receiver");
    exact(actual, background, "empty region geometry preserves every background field");
    exact(solve::build_mesh(inputs, nullptr), background, "uncut path accepts null cut receiver");
}

using BodyRows = std::map<BodyId, std::map<Index, std::vector<Real>>>;
BodyRows body_rows(const Output& out) {
    const auto& m = out.mesh;
    const auto& c = out.cut;
    BodyRows rows;
    const std::set<Local> cut(c.cut_elem.begin(), c.cut_elem.end());
    const std::set<Local> voids(c.void_elem.begin(), c.void_elem.end());
    for (std::size_t e = 0; e < m.elem_gid.size(); ++e)
        if (!cut.contains(static_cast<Local>(e)) && !voids.contains(static_cast<Local>(e)))
            rows[m.attr_table.entries.at(m.attribute[e] - 1).body][m.elem_gid[e]].push_back(
                bounds(m, e).volume());
    for (std::size_t row = 0; row < c.cut_elem.size(); ++row) {
        const auto e = static_cast<std::size_t>(c.cut_elem[row]);
        for (auto sub = c.sub_off[row]; sub < c.sub_off[row + 1]; ++sub)
            rows[m.attr_table.entries.at(c.sub_attribute.at(sub) - 1).body][m.elem_gid[e]]
                .push_back(bounds(m, e).volume() * c.sub_volfrac.at(sub));
    }
    for (auto& [body, gids] : rows) {
        (void)body;
        for (auto& [gid, pieces] : gids) {
            (void)gid;
            std::sort(pieces.begin(), pieces.end());
        }
    }
    return rows;
}
Real body_volume(const BodyRows& rows, BodyId body) {
    long double volume = 0;
    for (const auto& [gid, pieces] : rows.at(body)) {
        (void)gid;
        for (const auto piece : pieces)
            volume += piece;
    }
    return static_cast<Real>(volume);
}
void multiple_bodies() {
    StackModel stack;
    stack.id = "same-layer-multiple-bodies";
    stack.unit = "m";
    stack.outline.box = {0, 0, .02, .02};
    Layer layer;
    layer.name = "void-lid";
    layer.kind = "Explicit";
    layer.thickness = .0005;
    layer.n_elem_min = 1;
    layer.grading = 1;
    Inclusion lid;
    lid.name = lid.body = "lid";
    lid.material = "target";
    lid.footprint = {
        {.002, .002, .018, .018},
        {{.002, .002}, {.018, .002}, {.018, .0105}, {.0105, .0105}, {.0105, .018}, {.002, .018}}};
    Inclusion other;
    other.name = other.body = "other";
    other.material = "control";
    other.footprint = {{.0185, .0185, .0195, .0195},
                       {{.0185, .0185}, {.0195, .0185}, {.0195, .0195}, {.0185, .0195}}};
    layer.regions = {lid, other};
    stack.layers = {layer};
    GridOptions options;
    options.nx = options.ny = 2;
    options.levels = 1;
    auto build_mixed = [&](bool convex) {
        auto source = stack;
        if (convex)
            source.layers[0].regions[0].footprint.polygon = {
                {.002, .002}, {.018, .002}, {.018, .018}, {.002, .018}};
        auto mesh = value(build_tensor_grid(source, options), "mixed-body background");
        auto geometry = value(region_cut_planes(source, mesh), "mixed-body region geometry");
        check(!geometry.planes.empty(), "mixed case retains convex other-body planes");
        check(convex ? geometry.unions.empty() : geometry.unions.size() == 1,
              "mixed case includes target union alongside legacy planes");
        CutOptions cut_options;
        cut_options.export_polyhedra = true;
        auto cut = value(chipcae::mesh::cut::detail::apply_outline_cut_general(
                             mesh, source.outline, cut_options, geometry),
                         "mixed-body cut");
        check(cut.has_value(), "mixed-body cut arrays");
        return Output{std::move(mesh), std::move(*cut)};
    };
    const auto actual = build_mixed(false), control = build_mixed(true);
    const auto lid_id = actual.mesh.attr_table.bodies.at("lid");
    const auto other_id = actual.mesh.attr_table.bodies.at("other");
    check(lid_id != other_id, "distinct registered body IDs in one layer");
    const auto actual_rows = body_rows(actual), control_rows = body_rows(control);
    check(actual_rows.size() == 2 && control_rows.size() == 2, "exactly two surviving bodies");
    near(body_volume(actual_rows, lid_id), 9.9875e-8, 1e-12, "mixed L body volume");
    near(body_volume(control_rows, lid_id), 1.28e-7, 1e-12, "mixed convex body volume");
    near(body_volume(actual_rows, other_id), 5e-10, 1e-12, "mixed other body volume");
    near(body_volume(control_rows, other_id), 5e-10, 1e-12, "control other body volume");
    exact(actual_rows.at(other_id),
          control_rows.at(other_id),
          "other body parent GIDs and each piece volume remain bitwise identical");
    std::cout << "mixed L=" << body_volume(actual_rows, lid_id)
              << " convex=" << body_volume(control_rows, lid_id)
              << " other=" << body_volume(actual_rows, other_id) << '\n';
}
Real run(const std::filesystem::path& root, const std::string& name) {
    Real error = 0;
    Fixture f(root / name);
    if (name == "chamfer_lid_octagon") {
        auto legacy = f.background();
        const auto body = legacy.attr_table.bodies.at("fixture-body");
        CutGeometry planes;
        // Independent equivalent legacy half-spaces, in fixture ring order.
        for (std::size_t i = 0; i < f.ring.size(); ++i) {
            const auto a = f.ring[i], b = f.ring[(i + 1) % f.ring.size()];
            const Real dx = b[0] - a[0], dy = b[1] - a[1];
            Plane p;
            p.body = body;
            if (dx == 0) {
                p.n = {dy > 0 ? Real(1) : Real(-1), 0, 0};
                p.d = p.n[0] * a[0];
            } else if (dy == 0) {
                p.n = {0, dx > 0 ? Real(-1) : Real(1), 0};
                p.d = p.n[1] * a[1];
            } else {
                const Real length = std::hypot(dx, dy);
                p.n = {dy / length, -dx / length, 0};
                p.d = p.n[0] * a[0] + p.n[1] * a[1];
            }
            planes.planes.push_back(p);
        }
        const auto a = value(apply_outline_cut(legacy, f.stack().outline, f.options(), planes),
                             "equivalent legacy region planes");
        const auto b = build(f, f.options());
        check(a.has_value(), "legacy chamfer cut arrays exist");
        exact(legacy, b.mesh, "chamfer mesh every field");
        exact(*a, b.cut, "chamfer cut every field");
        error = invariants(f, b);
    } else if (name == "convex_split2") {
        const auto canonical = build(f, f.options());
        error = invariants(f, canonical);
        for (const auto* key : {"repeated_closing_outline", "consecutive_duplicate_outline"}) {
            f.ring.clear();
            for (const auto& p : f.input.at(key).array_range())
                f.ring.push_back({number(p.at(0)), number(p.at(1))});
            const auto duplicate = build(f, f.options());
            exact(canonical.mesh, duplicate.mesh, std::string(key) + " region mesh");
            exact(canonical.cut, duplicate.cut, std::string(key) + " region cut");
        }
    } else if (name == "l1_corner") {
        for (const Real threshold : {.001, .0005}) {
            auto options = f.options();
            options.small_sub_vf = threshold;
            const auto out = build(f, options);
            error = std::max(error, invariants(f, out));
            l1(f, out, threshold);
        }
    } else {
        const auto out = build(f, f.options());
        error = invariants(f, out);
    }
    return error;
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "expected fixture directory argument\n";
        return 1;
    }
    chipcae::solve::detail::KokkosSession kokkos;
    int failures = 0;
    for (const auto& [name, test] : std::array<std::pair<const char*, void (*)()>, 2>{
             {{"empty region geometry early return", empty_region_geometry},
              {"multiple bodies in one layer", multiple_bodies}}}) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    }
    Real maximum_error = 0;
    std::size_t fixture_count = 0;
    for (const std::string name :
         {"l_shape", "v_shape", "r_shape", "l1_corner", "convex_split2", "chamfer_lid_octagon"}) {
        try {
            const auto error = run(argv[1], name);
            if (name == "l_shape" || name == "v_shape" || name == "r_shape" ||
                name == "l1_corner") {
                maximum_error = std::max(maximum_error, error);
                ++fixture_count;
            }
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    }
    std::cout << "four-fixture maximum volume relative error=" << std::setprecision(17)
              << maximum_error << '\n';
    if (fixture_count != 4 || !std::isfinite(maximum_error) || maximum_error > 1e-12)
        ++failures;
    return failures == 0 ? 0 : 1;
}

#endif
