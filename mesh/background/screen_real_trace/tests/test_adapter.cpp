#include "detail.hpp"

#include <iomanip>
#include <iostream>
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
        check(layers.at(1).coordinates.empty() && layers.at(3).coordinates.empty() &&
                  layers.at(2).ring_offsets.size() == 3,
              "barrel on wrong layer");
        check(std::holds_alternative<DrillV1>(m.connections.at(0).section), "via ownership");
    } else if (name == "span") {
        check(m.connections.size() == 2 && m.connections[0].id == "v" && m.connections[1].id == "V",
              "case or connection order lost");
    } else if (name == "order") {
        check(m.cells == 24 && layers.at(1).name == "M2" && layers.at(2).name == "M10",
              "layer order");
    } else if (name == "million") {
        check(m.cells == 1000000, "wrong grid");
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
