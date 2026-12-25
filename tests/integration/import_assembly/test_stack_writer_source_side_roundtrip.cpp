#include "writer_test_support.hpp"

#include <chrono>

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
        for (const auto* side : {"TOP", "BOTTOM", "INTERNAL", "ALL", "NONE"}) {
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
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
#else
    std::cerr << "source_side roundtrip requires JSON support\n";
    return 1;
#endif
}
