#include "writer_test_support.hpp"

#include <chrono>
#ifdef CHIPCAE_TEST_ECAD_SIDE
#include "chipcae/geometry/assembly.hpp"
#include "chipcae/geometry/ecad/ipc2581.hpp"
#endif

int main() {
#ifdef SP4_HAS_JSONCONS
    using namespace chipcae::mesh;
    using sp4_test::require;
    try {
        const auto dir =
            std::filesystem::temp_directory_path() /
            ("source-side-roundtrip-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
        struct Cleanup {
            std::filesystem::path path;
            ~Cleanup() { std::filesystem::remove_all(path); }
        } cleanup{dir};
        const auto schema =
            std::filesystem::path(CHIPCAE_SOURCE_DIR) / "schema/stack-0.2.schema.json";
        // Explicit synthetic input, including defaults, so byte comparison tests the
        // canonical serialization contract rather than whitespace or body fallback.
        const auto legacy = jsoncons::json::parse(R"({
            "id":"side-roundtrip","unit":"m","symmetry":"none","package_type":"test",
            "outline":{"box":[0.0,0.0,1.0,1.0]},
            "layers":[{"name":"core","body":"core","kind":"Homogenized",
                       "material":"fr4_eq","thickness":0.001,"grading":1.0,"n_elem_min":1}]
        })");
        const auto input = dir / "input.json";
        const auto output = dir / "output.json";
        auto save = [&](const jsoncons::json& document) {
            std::ofstream file(input);
            file << document << '\n';
            file.close();
            require(bool(file), "write synthetic stack");
        };
        save(legacy);
        const auto old = load_stack(input, schema);
        require(bool(old), old ? "" : "legacy stack load: " + old.error().reason);
        require(old.value().layers.at(0).source_side.empty(), "legacy side defaults empty");
        require(bool(chipcae::importer::write_stack(old.value(), output)), "write legacy stack");
        const auto old_json = jsoncons::json::parse(sp4_test::bytes(output));
        require(!old_json["layers"][0].contains("source_side"), "do not add source_side");
        for (const auto* side : {"TOP", "BOTTOM", "INTERNAL", "ALL", "NONE", "BOTH"}) {
            auto document = legacy;
            document["layers"][0]["source_side"] = side;
            save(document);
            const auto before = sp4_test::bytes(input);
            const auto loaded = load_stack(input, schema);
            require(bool(loaded), std::string("load side ") + side);
            require(loaded.value().layers.at(0).source_side == side, "load exact side value");
            require(bool(chipcae::importer::write_stack(loaded.value(), output)), "write side");
            require(before == sp4_test::bytes(output), "side stack byte-identical roundtrip");
        }
        for (const auto* side : {"LEFT", "top", ""}) {
            auto invalid = legacy;
            invalid["layers"][0]["source_side"] = side;
            save(invalid);
            const auto rejected = load_stack(input, schema);
            require(!rejected, "schema must reject out-of-enum source_side");
        }
#ifdef CHIPCAE_TEST_ECAD_SIDE
        namespace ecad = chipcae::geometry::ecad;
        namespace geometry = chipcae::geometry;
        const auto fixture = std::filesystem::path(CHIPCAE_SOURCE_DIR) /
                             "tests/integration/import_assembly/fixtures/side_both.xml";
        auto imported = ecad::read_ipc2581(fixture);
        require(bool(imported), "read raw IPC fixture");
        require(imported.model.omitted_masks.size() == 3, "capture three synthetic masks");
        require(imported.model.omitted_masks[2].layer.source_side == "BOTH",
                "raw IPC BOTH provenance must survive reader capture");
        const auto map = dir / "map.json";
        {
            std::ofstream file(map);
            file << R"({"FR4":"core_eq","layer:top_mask":"mask_eq",
                        "layer:bottom_mask":"mask_eq","layer:both_mask":"mask_eq"})";
        }
        std::string error;
        require(ecad::restore_solder_masks(imported.model, map, &error), "restore raw masks");
        require(ecad::apply_material_map(imported.model, map, &error), "map raw IPC materials");
        require(ecad::to_stack(imported.model, input, dir / "raw.polyset", &error),
                "export raw IPC stack");
        const auto raw = load_stack(input, schema);
        require(bool(raw), "load raw IPC stack");
        require(bool(chipcae::importer::write_stack(raw.value(), output)), "write raw stack");
        const auto first = sp4_test::bytes(output);
        const auto reloaded = load_stack(output, schema);
        require(bool(reloaded), "reload raw stack");
        require(bool(chipcae::importer::write_stack(reloaded.value(), output)),
                "rewrite raw stack");
        require(first == sp4_test::bytes(output), "raw stack canonical byte roundtrip");
        const std::array<std::string, 4> ids{"top_mask", "core", "bottom_mask", "both_mask"};
        const std::array<std::string, 4> sides{"TOP", "INTERNAL", "BOTTOM", "BOTH"};
        const std::array<double, 4> thicknesses{1e-5, 1e-4, 1e-5, 1e-5};
        require(reloaded.value().layers.size() == ids.size(), "BOTH never duplicates a layer");
        double z = 0;
        for (std::size_t i = 0; i < ids.size(); ++i) {
            const auto& layer = reloaded.value().layers[i];
            require(layer.name == ids[i] && layer.source_side == sides[i], "raw identity and side");
            require(std::abs(layer.thickness - thicknesses[i]) < 1e-15, "raw thickness unchanged");
            geometry::SlabSection section{
                geometry::Ring{{{0, 0}, {.001, 0}, {.001, .001}, {0, .001}}}, {}};
            const std::vector<geometry::Slab> local{{0, 2e-5, {section}}};
            for (auto side : {geometry::AttachSide::top, geometry::AttachSide::bottom}) {
                geometry::AttachPlacement attach;
                attach.target = "layer:" + ids[i];
                attach.side = side;
                const auto placed = geometry::place(local, attach, reloaded.value());
                require(bool(placed) && placed.value().slabs.size() == 1, "single physical attach");
                const double expected =
                    side == geometry::AttachSide::top ? z + thicknesses[i] : z - 2e-5;
                require(std::abs(placed.value().slabs[0].z0 - expected) < 1e-15,
                        "source side must not change numeric attach face");
            }
            z += thicknesses[i];
        }
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
#else
    std::cerr << "source_side roundtrip requires JSON support\n";
    return 1;
#endif
}
