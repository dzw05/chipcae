#include "chipcae/solvers/struct_thermal/mapped_file.hpp"
#include "detail.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

using namespace chipcae::mesh::screen_real_trace;
using namespace chipcae::mesh::screen_real_trace::detail;
namespace st = chipcae::solvers::struct_thermal;
namespace {
void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
Json ref(const fs::path& p) {
    auto data = read_file(p, "fixture");
    return object({{"logical_name", p.filename().string()},
                   {"path", p.filename().string()},
                   {"length", data.size()},
                   {"sha256", digest(data)}});
}
void prepare(const fs::path& fixture, const fs::path& root) {
    fs::create_directories(root);
    fs::copy_file(fixture / "board.xml", root / "board.xml", fs::copy_options::overwrite_existing);
    auto board = read_file(root / "board.xml", "fixture");
    board.insert(board.find("</Step>"),
                 "<DictionaryLineDesc><EntryLineDesc id='view-line'><LineDesc lineWidth='1'/>"
                 "</EntryLineDesc></DictionaryLineDesc><Package name='view-package'>"
                 "<Outline><Polygon><PolyBegin x='0' y='0'/><PolyStepSegment x='8' y='0'/>"
                 "<PolyStepSegment x='8' y='6'/><PolyStepSegment x='0' y='6'/></Polygon></Outline>"
                 "<OtherSideView><Outline><Polygon><PolyBegin x='1' y='1'/>"
                 "<PolyStepSegment x='3' y='1'/><PolyStepSegment x='3' y='4'/>"
                 "<PolyStepSegment x='1' y='4'/><PolyStepSegment x='1' y='1'/></Polygon>"
                 "<LineDescRef id='view-line'/></Outline></OtherSideView></Package>"
                 "<Component refDes='view-component' packageRef='view-package'>"
                 "<Xform rotation='90' mirror='true'/><Location x='10' y='20'/></Component>");
    write_file(root / "board.xml", board);
    write_file(
        root / "map.json",
        R"({"Copper":"cu","Resin":"resin_eq","copper_base":"resin_eq","copper_base@B.Cu":"resin_eq","copper_base@M.Cu":"resin_eq","copper_base@F.Cu":"resin_eq","SOLDERMASK":"mask_eq"})");
    write_file(root / "authorization.txt", "Synthetic fixture, mapping authorized.\n");
    Json layers = array();
    const std::vector<std::string> names{
        "B.Mask", "B.Cu", "Core1", "M.Cu", "Core2", "F.Cu", "F.Mask"};
    for (const auto& name : names) {
        bool copper = name.find("Cu") != std::string::npos;
        bool mask = name.find("Mask") != std::string::npos;
        layers.push_back(object({{"layer_id", name},
                                 {"material_id", mask ? "mask_eq" : "resin_eq"},
                                 {"thickness_um", (copper || mask) ? 10 : 20},
                                 {"copper_thickness_um", copper ? 10 : 0}}));
    }
    auto manifest = object(
        {{"schema", "chipcae.screen-trace-real/1"},
         {"source",
          object({{"id", "mapped-synthetic"}, {"kind", "synthetic"}, {"format", "ipc2581"}})},
         {"originals", array({ref(root / "board.xml")})},
         {"authorization", ref(root / "authorization.txt")},
         {"import_products", object({{"stack", "stack.json"}, {"polyset", "copper.polyset"}})},
         {"material_map", ref(root / "map.json")},
         {"layers", layers},
         {"materials",
          array({object({{"material_id", "cu"}, {"k_W_mK", 100}, {"source", "synthetic"}}),
                 object({{"material_id", "resin_eq"}, {"k_W_mK", 1}, {"source", "synthetic"}}),
                 object({{"material_id", "mask_eq"}, {"k_W_mK", 0.2}, {"source", "synthetic"}})})},
         {"connection_source", "synthetic"},
         {"connections",
          array({object(
              {{"connection_id", "V1"},
               {"feature", "via"},
               {"first", "B.Cu"},
               {"last", "F.Cu"},
               {"metal", "cu"},
               {"ownership", "imported"},
               {"section",
                object(
                    {{"center_um", array({500, 500})}, {"diameter_um", 80}, {"wall_um", 10}})}})})},
         {"grid_m",
          object(
              {{"x", array({0, 0.0004, 0.001})},
               {"y", array({0, 0.0005, 0.001})},
               {"z", array({0, 0.00001, 0.00002, 0.00004, 0.00005, 0.00007, 0.00008, 0.00009})}})},
         {"representation", "diag3"}});
    write_file(root / "manifest.json", canonical(manifest));
    auto baseline_manifest = load_manifest(root / "manifest.json");
    check(bool(baseline_manifest), "baseline manifest");
    fs::create_directory(root / "precision-baseline");
    const auto baseline = prepare_inputs(baseline_manifest.value(), root / "precision-baseline");
    check(bool(baseline), "baseline import");
    // Nonintegral drill centers must survive the production import and exporter.
    for (const bool mismatch : {false, true}) {
        auto loaded = load_manifest(root / "manifest.json");
        check(bool(loaded), "precision manifest");
        auto m = std::move(loaded.value());
        const auto hole = m.raw_layout.find("<Hole name=\"V1\"");
        check(hole != std::string::npos, "precision hole");
        const auto y = m.raw_layout.find("y=\"500\"", hole);
        m.raw_layout.replace(y, 7, "y=\"500.05\"");
        auto& drill = std::get<DrillV1>(m.connections.at(0).section);
        drill.center_um[1] = mismatch ? 500.06 : 500.05;
        auto stage = root / (mismatch ? "precision-bad" : "precision-good");
        fs::create_directory(stage);
        const auto result = prepare_inputs(m, stage);
        check(bool(result) != mismatch, "fractional center preservation and mismatch rejection");
        if (!result)
            check(result.error().reason.find("center mismatch") != std::string::npos,
                  "wrong precision rejection");
        if (result) {
            const auto& a = baseline.value().polyset;
            const auto& b = result.value().polyset;
            const auto layer = [](const auto& poly) -> const auto& {
                return *std::find_if(poly.layers.begin(), poly.layers.end(), [](const auto& l) {
                    return l.name == "Core1";
                });
            };
            const auto& before = layer(a).coordinates;
            const auto& after = layer(b).coordinates;
            check(before.size() == after.size() && !after.empty(), "barrel vertices");
            for (std::size_t i = 0; i < after.size(); ++i) {
                const double delta = after[i] * b.dbu_m - before[i] * a.dbu_m;
                check(std::abs(delta - (i % 2 ? 0.05e-6 : 0)) <= 1e-12,
                      "exported barrel must translate by the source center displacement");
            }
        }
    }
    // Negative controls are fed to the same production parser and entry point.
    auto conditions =
        parse_json(read_file(fixture / "conditions.json", "conditions"), "conditions");
    auto bad = conditions;
    bad["surface_sources"] = array();
    write_file(root / "empty-source.json", canonical(bad));
    bad = conditions;
    bad["boundaries"].erase(bad["boundaries"].array_range().begin());
    write_file(root / "missing-boundary.json", canonical(bad));
    bad = conditions;
    bad["profile"] = "rb1_first_run";
    write_file(root / "unassembled-real.json", canonical(bad));
    auto duplicate = canonical(conditions);
    const auto watts = duplicate.find("\"watts\":30");
    check(watts != std::string::npos, "duplicate-key fixture marker");
    duplicate.replace(watts, 10, "\"watts\":30,\"watts\":30");
    write_file(root / "duplicate-key.json", duplicate);
}
void inspect(const fs::path& root) {
    auto output = root / "projection";
    auto evidence = parse_json(read_file(output / "evidence.json", "evidence"), "evidence");
    const auto views_data = read_file(output / "component-views.json", "component-views");
    check(evidence.at("component_views").at("sha256").as<std::string>() == digest(views_data),
          "component geometry file must be sealed by native evidence");
    auto views = parse_json(views_data, "component-views");
    const auto& view = views.at("views")[0];
    check(view.at("primary_outline_m").size() == 4 && view.at("other_side_outline_m").size() == 5,
          "primary and opposite geometry must remain separate on disk");
    check(std::abs(view.at("other_side_outline_m")[0][0].as<double>() - 9e-6) < 1e-15 &&
              std::abs(view.at("other_side_outline_m")[0][1].as<double>() - 19e-6) < 1e-15,
          "disk opposite geometry must use exactly one component placement");
    const auto data = read_file(output / "mapped_problem.txt", "mapping");
    check(evidence.at("mapped_problem").at("sha256").as<std::string>() == digest(data),
          "mapping SHA mismatch");
    auto p = st::read_mapped_file(output / "mapped_problem.txt");
    check(bool(p), "production mapping parser rejected generated file");
    // A second pass through the exact importer/mapper must agree bit-for-bit.
    auto m = load_manifest(root / "manifest.json");
    check(bool(m), "manifest");
    check(p.value().material.size() == m.value().cells, "fixture dimensions");
    fs::create_directory(root / "replay-stage");
    auto input = prepare_inputs(m.value(), root / "replay-stage");
    check(bool(input), "import");
    // Exercise the production descriptive ledger, including its rejection paths.
    std::size_t pickup_case = 0;
    for (const auto& [point, accepted] : std::vector<std::pair<std::string, bool>>{
             {"<PickupPoint x='0' y='0'/>", true},
             {"<PickupPoint x='nan' y='0'/>", false},
             {"<PickupPoint x='0' y='0' thickness='1'/>", false},
             {"<PickupPoint x='0' y='0'><Location x='0' y='0'/></PickupPoint>", false},
             {"<PickupPoint x='0' y='0'/><PickupPoint x='1' y='0'/>", false}}) {
        auto variant = m.value();
        const auto end = variant.raw_layout.find("</Step>");
        check(end != std::string::npos, "pickup fixture insertion point");
        variant.raw_layout.insert(end,
                                  "<Package name='handling'>" + point +
                                      "</Package>"
                                      "<Component refDes='U' packageRef='handling'>"
                                      "<Location x='0' y='0'/></Component>");
        auto stage = root / ("pickup-stage-" + std::to_string(pickup_case++));
        fs::create_directory(stage);
        auto imported = prepare_inputs(variant, stage);
        check(bool(imported) == accepted, "pickup production acceptance");
        if (imported) {
            check(std::any_of(imported.value().warnings.begin(),
                              imported.value().warnings.end(),
                              [](const auto& warning) {
                                  return warning.find("evidence=pickup-point") != std::string::npos;
                              }),
                  "pickup source evidence lost");
            check(imported.value().polyset.layers.size() == input.value().polyset.layers.size(),
                  "handling point changed thermal layers");
        } else {
            check(imported.error().reason.find("UNSUPPORTED") != std::string::npos,
                  "pickup must fail at unsupported gate");
        }
    }
    for (const auto& [attributes, accepted] :
         std::vector<std::pair<std::string, bool>>{{"units='MICRON'", true},
                                                   {"units='INCH'", false},
                                                   {"units='MICRON' mystery='1'", false}}) {
        auto variant = m.value();
        const auto end = variant.raw_layout.find("</Step>");
        check(end != std::string::npos, "user catalog fixture insertion point");
        variant.raw_layout.insert(
            end,
            "<DictionaryUser " + attributes +
                "><EntryUser id='user-circle'><UserSpecial>"
                "<Circle diameter='100'><LineDesc lineWidth='100' lineEnd='ROUND'/>"
                "<FillDesc fillProperty='HOLLOW'/></Circle></UserSpecial></EntryUser>"
                "</DictionaryUser><PadStackDef name='user-stack'><PadstackPadDef layerRef='F.Cu'>"
                "<Location x='0' y='0'/><UserPrimitiveRef id='user-circle'/></PadstackPadDef>"
                "</PadStackDef><LayerFeature layerRef='F.Cu'><Set><Pad padstackDefRef='user-stack'>"
                "<Location x='800' y='800'/></Pad></Set></LayerFeature>");
        auto stage = root / ("user-catalog-stage-" + std::to_string(pickup_case++));
        fs::create_directory(stage);
        auto imported = prepare_inputs(variant, stage);
        check(bool(imported) == accepted, "user catalog production acceptance");
        if (imported)
            check(std::any_of(imported.value().warnings.begin(),
                              imported.value().warnings.end(),
                              [](const auto& warning) {
                                  return warning.find("evidence=user-geometry-catalog") !=
                                         std::string::npos;
                              }),
                  "consumed user geometry source evidence lost");
        else
            check(imported.error().reason.find("UNSUPPORTED") != std::string::npos,
                  "invalid user catalog must fail at unsupported gate");
    }
    for (const auto& [description, accepted] : std::vector<std::pair<std::string, bool>>{
             {"<LineDesc lineWidth='0' lineEnd='ROUND'/>", true},
             {"<LineDesc lineWidth='nan'/>", false},
             {"<LineDesc lineWidth='0.1' thermal='400'/>", false}}) {
        auto variant = m.value();
        const auto end = variant.raw_layout.find("</Step>");
        check(end != std::string::npos, "outline fixture insertion point");
        variant.raw_layout.insert(
            end,
            "<DictionaryLineDesc><EntryLineDesc id='outline-line'>" + description +
                "</EntryLineDesc></DictionaryLineDesc><Package name='drawing'>"
                "<Outline><Polygon><PolyBegin x='0' y='0'/>"
                "<PolyStepSegment x='1' y='0'/><PolyStepSegment x='1' y='1'/>"
                "<PolyStepSegment x='0' y='1'/></Polygon>"
                "<LineDescRef id='outline-line'/></Outline></Package>");
        auto stage = root / ("outline-stage-" + std::to_string(pickup_case++));
        fs::create_directory(stage);
        auto imported = prepare_inputs(variant, stage);
        check(bool(imported) == accepted, "outline line catalog production acceptance");
        if (imported)
            check(std::any_of(imported.value().warnings.begin(),
                              imported.value().warnings.end(),
                              [](const auto& warning) {
                                  return warning.find("evidence=outline-line-catalog") !=
                                         std::string::npos;
                              }),
                  "line catalog source evidence lost");
        else
            check(imported.error().reason.find("UNSUPPORTED") != std::string::npos,
                  "invalid line catalog must fail at unsupported gate");
    }
    for (const auto& [layer, accepted] :
         std::vector<std::pair<std::string, bool>>{{"B.Cu", true}, {"UNKNOWN", false}}) {
        auto variant = m.value();
        const auto end = variant.raw_layout.find("</Step>");
        variant.raw_layout.insert(
            end,
            "<DictionaryStandard><EntryStandard id='unused-circle'><Circle diameter='100'/>"
            "</EntryStandard></DictionaryStandard><PadStackDef name='unused-stack'>"
            "<PadstackPadDef layerRef='" +
                layer +
                "' padUse='REGULAR'>"
                "<Location x='0' y='0'/><StandardPrimitiveRef id='unused-circle'/>"
                "</PadstackPadDef></PadStackDef><LayerFeature layerRef='F.Cu'><Set>"
                "<Pad padstackDefRef='unused-stack'><Location x='800' y='800'/>"
                "<StandardPrimitiveRef id='unused-circle'/></Pad></Set></LayerFeature>");
        auto stage = root / ("unused-stack-stage-" + std::to_string(pickup_case++));
        fs::create_directory(stage);
        auto imported = prepare_inputs(variant, stage);
        check(bool(imported) == accepted, "unused stack layer production acceptance");
        if (imported)
            check(std::count_if(imported.value().warnings.begin(),
                                imported.value().warnings.end(),
                                [](const auto& warning) {
                                    return warning.find("evidence=uninstantiated-padstack-layer") !=
                                           std::string::npos;
                                }) == 2,
                  "both unused template source records retained");
    }
    for (const auto& [ref, accepted] : std::vector<std::pair<std::string, bool>>{
             {"unused-circle", true}, {"unknown-circle", false}}) {
        auto variant = m.value();
        const auto end = variant.raw_layout.find("</Step>");
        variant.raw_layout.insert(
            end,
            "<DictionaryStandard><EntryStandard id='unused-circle'><Circle diameter='100'/>"
            "</EntryStandard></DictionaryStandard><PadStackDef name='mask-stack'>"
            "<PadstackPadDef layerRef='B.Cu' padUse='REGULAR'><Location x='0' y='0'/>"
            "<StandardPrimitiveRef id='unused-circle'/></PadstackPadDef></PadStackDef>"
            "<LayerFeature layerRef='F.Cu'><Set><Pad padstackDefRef='mask-stack'>"
            "<Location x='800' y='800'/><StandardPrimitiveRef id='unused-circle'/></Pad></Set>"
            "</LayerFeature>\n<LayerFeature layerRef='B.Mask'><Set><Pad "
            "padstackDefRef='mask-stack'>"
            "<Location x='800' y='800'/><StandardPrimitiveRef id='" +
                ref +
                "'/></Pad></Set>"
                "</LayerFeature>");
        auto mask_map = parse_json(variant.material_map, "mask-map");
        mask_map["soldermask_opening"] = "resin_eq";
        variant.material_map = canonical(mask_map);
        auto stage = root / ("unused-mask-stage-" + std::to_string(pickup_case++));
        fs::create_directory(stage);
        auto imported = prepare_inputs(variant, stage);
        check(bool(imported) == accepted, "unused template requires resolved mask opening too");
    }
    for (const auto& replacement : std::vector<std::pair<std::string, std::string>>{
             {"<OtherSideView>", "<OtherSideView mystery='1'>"},
             {"id='view-line'", "id='missing-view-line'"},
             {"<PolyStepSegment x='1' y='1'/>", "<PolyStepSegment x='2' y='1'/>"},
             {"rotation='90'", "rotation='nan'"},
             {"rotation='90'", "rotation='90' scaleFactor='2'"}}) {
        auto variant = m.value();
        auto& layout = variant.raw_layout;
        const auto position = layout.find(replacement.first);
        check(position != std::string::npos, "invalid view fixture marker");
        layout.replace(position, replacement.first.size(), replacement.second);
        auto stage = root / ("invalid-view-stage-" + std::to_string(pickup_case++));
        fs::create_directory(stage);
        check(!prepare_inputs(variant, stage), "unknown or ambiguous side view must block");
    }
    auto projection = map_native_projection(m.value(), input.value());
    check(bool(projection), "mapping");
    check(projection.value().material == p.value().material, "native IDs changed on disk");
    check(projection.value().materials.size() == p.value().materials.size(),
          "material table changed");
    for (std::size_t i = 0; i < p.value().materials.size(); ++i)
        check(projection.value().materials[i] == p.value().materials[i].k, "conductivity changed");
    for (auto suffix : {" garbage", " 0"}) {
        write_file(root / "bad-mapping.txt", data + suffix);
        check(!st::read_mapped_file(root / "bad-mapping.txt"), "trailing data accepted");
    }
    write_file(root / "bad-mapping.txt", data.substr(0, data.size() / 2));
    check(!st::read_mapped_file(root / "bad-mapping.txt"), "truncated mapping accepted");
    write_file(root / "bad-mapping.txt", "chipcae.mapped-problem/99\n");
    check(!st::read_mapped_file(root / "bad-mapping.txt"), "unknown mapping version accepted");
    check(!st::read_mapped_file(output / "mapped_problem.txt", 1), "grid limit ignored");
    std::cout << "mapped_problem SHA256=" << digest(data) << '\n';
}
void verify(const fs::path& root) {
    auto r = parse_json(read_file(root / "thermal" / "thermal.json", "thermal"), "thermal");
    check(r.at("mapping_sha256").as<std::string>() ==
              digest(read_file(root / "projection" / "mapped_problem.txt", "mapping")),
          "solver consumed mapping SHA mismatch");
    for (auto key : {"input_W", "injected_W", "external_W"})
        check(std::abs(r.at(key).as<double>() - 30) <= 3e-11, "30W balance");
    check(r.at("true_relative_residual").as<double>() <= 1e-12, "original residual");
    check(std::abs(r.at("side_outward_W").at("zmax").as<double>() - 30) <= 3e-11, "top discharge");
    for (auto side : {"xmin", "xmax", "ymin", "ymax", "zmin"})
        check(std::abs(r.at("side_outward_W").at(side).as<double>()) <= 3e-11, "adiabatic leakage");
    check(std::isfinite(r.at("receipt").at("temperature_K").as<double>()), "hotspot");
    check(!read_file(root / "thermal" / "temperature.csv", "field").empty(), "field missing");
    std::cout << "thermal disk readback receipt=" << r.at("receipt") << '\n';
}
} // namespace
int main(int argc, char** argv) try {
    check(argc == 4, "usage: test fixture scratch prepare|inspect|verify");
    if (std::string_view(argv[3]) == "prepare")
        prepare(argv[1], argv[2]);
    else if (std::string_view(argv[3]) == "inspect")
        inspect(argv[2]);
    else if (std::string_view(argv[3]) == "verify")
        verify(argv[2]);
    else
        check(false, "unknown mode");
    return 0;
} catch (const chipcae::mesh::Error& e) {
    std::cerr << e.path << ' ' << e.reason << '\n';
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
