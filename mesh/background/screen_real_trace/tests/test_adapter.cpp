#include "detail.hpp"

#include <cmath>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <regex>
#include <sstream>
#include <stdexcept>

using namespace chipcae::mesh::screen_real_trace;
using namespace chipcae::mesh::screen_real_trace::detail;

namespace {
void check(bool ok, const std::string& why) {
    if (!ok)
        throw std::runtime_error(why);
}

template <class T>
T take(chipcae::mesh::Expected<T> result) {
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}

void check_import(const fs::path& root, const std::string& name) {
    auto board = root / name;
    auto m = take(load_manifest(board / "manifest.json"));
    auto staging = board / "stage";
    fs::create_directory(staging);
    auto products = take(prepare_inputs(m, staging));
    check(!fs::exists(staging / "inputs"), "leaked local snapshots");
    const auto& layers = products.polyset.layers;
    if (name == "ring" || name == "odb") {
        check(layers.size() == 5 && m.cells == 20, "layer or grid size");
        for (std::size_t i = 1; i <= 3; ++i)
            check(layers[i].ring_offsets.size() == 3, "import lost a hole");
    } else if (name == "via") {
        check(!layers.at(1).coordinates.empty() && !layers.at(3).coordinates.empty() &&
                  layers.at(2).ring_offsets.size() == 3,
              "barrel on wrong layer");
        check(std::holds_alternative<DrillV1>(m.connections.at(0).section), "via ownership");
        check(products.attribution.holes.size() == 1 && products.attribution.rings.size() == 2 &&
                  products.attribution.holes[0].id == "V1" &&
                  !products.attribution.holes[0].analytic_union_m3 &&
                  products.attribution.holes[0].unverified_reason == "no_padstack",
              "import ownership or missing source lost");
        auto mapped = take(map_native_projection(m, products));
        check(mapped.attribution_counts.at("holes").as<std::size_t>() == 1 &&
                  mapped.attribution_counts.at("unassigned_holes").as<std::size_t>() == 0 &&
                  mapped.attribution_csv.find("UNVERIFIED,UNVERIFIED") != std::string::npos,
              "formal adapter lost per-hole diagnostics");
    } else if (name == "span") {
        check(m.connections.size() == 2 && m.connections[0].id == "v" && m.connections[1].id == "V",
              "case or connection order lost");
    } else if (name == "order") {
        check(m.cells == 24 && layers.at(1).name == "M2" && layers.at(2).name == "M10",
              "layer order");
    } else if (name == "million") {
        check(m.cells == 1000000, "wrong grid");
        check(products.polyset.dbu_m > 1e-7 && products.attribution.holes.empty() &&
                  products.attribution.rings.empty(),
              "no-via coarse DBU must not require a via output grid");
    } else {
        check(name == "gap" && m.connections.empty(), "documented empty inventory");
    }
    std::cout << "import OK " << name << '\n';
}
} // namespace

int main(int argc, char** argv) try {
    check(argc == 2 || argc == 3, "give the directory of generated cases");
    fs::path root = argv[1];
    check(canonical(parse_json(R"({"z":[1e-7,0.000001,1e21,-0.0,333333333.33333329],"a":"µ"})",
                               "vector")) ==
              R"({"a":"µ","z":[1e-7,0.000001,1e+21,0,333333333.3333333]})",
          "canonical numeric encoding");
    for (const bool mismatch : {false, true}) {
        auto m = take(load_manifest(root / "ring" / "manifest.json"));
        auto& xml = m.raw_layout;
        auto units = xml.find("MICRON");
        check(units != std::string::npos, "micron fixture");
        xml.replace(units, 6, "MILLIMETER");
        const std::regex thickness("thickness=\"([^\"]+)\"");
        std::string rewritten;
        std::size_t end = 0, index = 0;
        for (auto it = std::sregex_iterator(xml.begin(), xml.end(), thickness);
             it != std::sregex_iterator();
             ++it, ++index) {
            const auto& match = *it;
            rewritten += xml.substr(end, static_cast<std::size_t>(match.position()) - end);
            const double um = index == 0 ? 35.0 : std::stod(match[1].str());
            std::ostringstream value;
            value << std::setprecision(17) << um / 1000;
            rewritten += "thickness=\"" + value.str() + "\"";
            end = static_cast<std::size_t>(match.position() + match.length());
        }
        rewritten += xml.substr(end);
        xml = rewritten;
        m.layers.at(0).thickness_um = mismatch ? 35.000001 : 35;
        if (m.layers.at(0).copper_thickness_um > 0)
            m.layers.at(0).copper_thickness_um = m.layers.at(0).thickness_um;
        const auto stage = root / (mismatch ? "mm-bad" : "mm-good");
        fs::create_directory(stage);
        const auto imported = prepare_inputs(m, stage);
        check(bool(imported) != mismatch, "mm source exact conversion and thickness mismatch");
    }
    std::cout << "millimetre thickness positive/negative passed\n";
    if (argc == 3)
        return 0;
    for (auto name : {"ring", "odb", "via", "span", "gap", "order", "million"})
        check_import(root, name);
    for (const int variant : {0, 1, 2, 3, 4, 6, 5, 7}) {
        auto m = take(load_manifest(root / "via" / "manifest.json"));
        const auto diameter = std::get<DrillV1>(m.connections[0].section).diameter_um;
        std::ostringstream declarations;
        declarations << std::setprecision(17)
                     << "<DictionaryStandard><EntryStandard id='pad'><Circle "
                        "diameter='4'/></EntryStandard></DictionaryStandard>"
                     << "<PadStackDef name='P'><PadstackHoleDef diameter='" << diameter
                     << "' platingStatus='VIA'/></PadStackDef>";
        auto& xml = m.raw_layout;
        xml.insert(xml.find("<CadData>") + 9, declarations.str());
        xml.insert(xml.find("<Hole ") + 6, "padstackDefRef='P' ");
        for (const auto* layer : {"L2", "L4"}) {
            if (variant == 3 && std::string(layer) == "L4")
                continue;
            const std::string feature =
                "<LayerFeature layerRef='" + std::string(layer) +
                "'><Set net='N'><Pad padstackDefRef='P'><Location x='3' y='3'/>"
                "<StandardPrimitiveRef id='pad'/></Pad></Set></LayerFeature>";
            xml.insert(xml.find("</Step>"), feature);
            if (variant == 1)
                xml.insert(xml.find("</Step>"), feature);
            if (variant == 7) {
                // A smaller disk at the same pad position nests inside the larger one;
                // the certified union is still the largest disk.
                auto inner = feature;
                inner.replace(inner.find("id='pad'"), 8, "id='pad_inner'");
                xml.insert(xml.find("</Step>"), inner);
            }
        }
        if (variant == 7)
            xml.insert(xml.find("</DictionaryStandard>"),
                       "<EntryStandard id='pad_inner'><Circle diameter='2'/></EntryStandard>");
        const auto hole_set = xml.rfind("<Set>", xml.find("<Hole "));
        xml.replace(hole_set, 5, "<Set net='N'>");
        if (variant >= 4) {
            // Real exports bind drill identity through Set geometry, not Hole attributes.
            const auto ref = xml.find("padstackDefRef='P' ", xml.find("<Hole "));
            xml.erase(ref, std::string("padstackDefRef='P' ").size());
            const auto set = xml.rfind("<Set net='N'>", xml.find("<Hole "));
            xml.replace(set, 13, "<Set net='N' geometry='P'>");
        }
        if (variant == 6) {
            const auto begin = xml.find("<Property name=\"PLATING_THICKNESS\"");
            const auto end = xml.find("/>", begin);
            xml.erase(begin, end + 2 - begin);
            std::get<DrillV1>(m.connections[0].section).wall_um = .01;
            auto mapping = parse_json(m.material_map, "synthetic map");
            mapping["via_plating_thickness_m"] =
                std::get<DrillV1>(m.connections[0].section).wall_um * 1e-6;
            mapping["via_plating_thickness_source"] = "synthetic explicit wall";
            m.material_map = canonical(mapping);
        }
        if (variant == 5) {
            // A PadStackDef can contain only pad definitions; the Hole itself
            // supplies the drill diameter, so identity must not require a HoleDef.
            const auto begin = xml.find("<PadstackHoleDef ");
            const auto end = xml.find("/>", begin);
            xml.erase(begin, end + 2 - begin);
        }
        if (variant == 2) {
            const auto circle = xml.find("<Circle diameter='4'/>");
            check(circle != std::string::npos, "source primitive insertion point");
            xml.replace(circle, 22, "<RectCenter width='4' height='4'/>");
        }
        // This is newly generated synthetic source; bind its own fingerprint.
        m.inventory["originals"][0]["sha256"] = digest(xml);
        auto stage = root / ("source-attribution-" + std::to_string(variant));
        fs::create_directory(stage);
        auto products = take(prepare_inputs(m, stage));
        const auto& a = products.attribution;
        check(a.holes.size() == 1 && a.holes[0].net == "N" && a.holes[0].padstack == "P" &&
                  a.holes[0].analytic_union_m3.has_value() == (variant < 2 || variant >= 4) &&
                  a.sources.size() == (variant == 3 ? 1 : 2),
              "pre-union pad source propagation");
        check(a.holes[0].unverified_reason == (variant == 2   ? "non_circular_pad"
                                               : variant == 3 ? "missing_endpoint_pad"
                                                              : ""),
              "source failure reason classification");
        const double outer = diameter * 1e-6 / 2;
        const double wall = std::get<DrillV1>(m.connections[0].section).wall_um * 1e-6;
        const double expected =
            std::numbers::pi * (2 * 4e-12 * 10e-6 + (2 * outer * wall - wall * wall) * 10e-6);
        if (variant < 2 || variant >= 4)
            check(std::abs(*a.holes[0].analytic_union_m3 - expected) <= expected * 1e-12,
                  "independent source disk union plus barrel volume");
        auto mapped = take(map_native_projection(m, products));
        check(mapped.attribution_counts.at("holes").as<std::size_t>() == 1 &&
                  mapped.attribution_counts.at("unassigned_holes").as<std::size_t>() == 0,
              "source-backed positive must reach formal attribution");
        if (variant >= 4) {
            products.attribution = {};
            const auto plain = take(map_native_projection(m, products));
            check(canonical(mapped.mapper) == canonical(plain.mapper) &&
                      mapped.fraction == plain.fraction && mapped.material == plain.material &&
                      mapped.materials == plain.materials &&
                      mapped.layer_volume_m3 == plain.layer_volume_m3,
                  "Set geometry source diagnostics changed the formal mapping");
        }
    }
    // Exercise the production importer with synthetic XML, including rejection paths.
    const std::vector<std::pair<std::string, bool>> metadata_cases{
        {"<Content><LayerRef name='L2'/><StepRef name='board'/>"
         "<FunctionMode mode='ASSEMBLY'/></Content>",
         true},
        {"<Content><LayerRef name='missing'/></Content>", false},
        {"<Content><StepRef name='missing'/></Content>", false},
        {"<Layer name='L2' layerFunction='SIGNAL'/><Content><LayerRef name='L2'/></Content>",
         false},
        {"<Content><LayerRef name='L2'><Location x='0' y='0'/></LayerRef></Content>", false},
        {"<Content><FunctionMode mode='UNKNOWN'/></Content>", false},
        {"<Content><LayerRef name='L2' thickness='4'/></Content>", false},
        {"<LogisticHeader><Role/></LogisticHeader>", true},
        {"<LogisticHeader><UnknownMetadata/></LogisticHeader>", false},
        {"<Spec name='electrical'><Dielectric type='LOSS_TANGENT'>"
         "<Property value='0.01'/></Dielectric></Spec>",
         true},
        {"<Spec name='thermal'><Conductor type='THERMAL_CONDUCTIVITY'>"
         "<Property value='400'/></Conductor></Spec>",
         false},
        {"<Layer name='paste' layerFunction='SOLDERPASTE'/><Stackup><StackupGroup>"
         "<StackupLayer layerOrGroupRef='paste' thickness='0'/></StackupGroup></Stackup>",
         true},
        {"<Layer name='paste' layerFunction='SOLDERPASTE'/><Stackup><StackupGroup>"
         "<StackupLayer layerOrGroupRef='paste' thickness='1'/></StackupGroup></Stackup>",
         false},
        {"<Layer name='paste' layerFunction='SOLDERPASTE'/><Stackup><StackupGroup>"
         "<StackupLayer layerOrGroupRef='paste' thickness='nan'/></StackupGroup></Stackup>",
         false},
        {"<Layer name='paste' layerFunction='SOLDERPASTE'/><Stackup><StackupGroup>"
         "<StackupLayer layerOrGroupRef='paste' thickness='0'/>"
         "<StackupLayer layerOrGroupRef='paste' thickness='1'/></StackupGroup></Stackup>",
         false}};
    for (std::size_t i = 0; i < metadata_cases.size(); ++i) {
        auto m = take(load_manifest(root / "ring" / "manifest.json"));
        const auto pos = m.raw_layout.find("<CadData>");
        check(pos != std::string::npos, "synthetic XML insertion point");
        m.raw_layout.insert(pos + 9, metadata_cases[i].first);
        const auto staging = root / ("metadata-stage-" + std::to_string(i));
        fs::create_directory(staging);
        auto result = prepare_inputs(m, staging);
        check(static_cast<bool>(result) == metadata_cases[i].second,
              "metadata case " + std::to_string(i));
        if (result)
            check(!result.value().warnings.empty(), "accepted source evidence must survive");
        else
            check(result.error().reason.find("UNSUPPORTED") != std::string::npos,
                  "unknown physical data must remain diagnosed");
    }
    for (auto field : {"authorization", "originals", "connections"}) {
        auto dir = root / field;
        auto m = take(load_manifest(dir / "manifest.json"));
        check(m.missing == std::vector<std::string>{field}, "wrong missing field");
        for (int replay = 0; replay < 2; ++replay) {
            auto stage = dir / ("stage" + std::to_string(replay));
            fs::create_directory(stage);
            RunEvidenceV1 cost;
            take(write_evidence(stage, dir / "result", m, nullptr, cost));
        }
        std::cout << "missing evidence and replay OK " << field << '\n';
    }
    return 0;
} catch (const chipcae::mesh::Error& e) {
    std::cerr << e.path << " " << e.reason << '\n';
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
