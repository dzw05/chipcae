#include <chipcae/mesh/screen_real_trace/v1.hpp>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <regex>
#include <sstream>

namespace trace = chipcae::mesh::screen_real_trace;
namespace fs = std::filesystem;
std::string polygon(int size) {
    return "<Polygon><PolyBegin x='0' y='0'/><PolyStepSegment x='" + std::to_string(size) +
           "' y='0'/><PolyStepSegment x='" + std::to_string(size) + "' y='" + std::to_string(size) +
           "'/><PolyStepSegment x='0' y='" + std::to_string(size) + "'/></Polygon>";
}
trace::ManifestV1 manifest(bool upper) {
    trace::ManifestV1 m;
    m.format = "ipc2581";
    m.stack_name = "stack.json";
    m.polyset_name = "board.polyset";
    m.material_map = R"({"Copper":"cu","Resin":"resin_eq","copper_base":"resin_eq"})";
    m.conductivity = {{"cu", 400}, {"resin_eq", 0.3}};
    m.layers = {{"L0", "resin_eq", 10, 10}, {"L1", "resin_eq", 10, 0}, {"L2", "resin_eq", 10, 10}};
    m.connections.push_back({"V", "via", "L0", "L2", "cu", trace::DrillV1{{10, 10}, 4, 1}});
    m.raw_layout = "<IPC-2581 revision='C'><Ecad><CadHeader units='MICRON'/><CadData>"
                   "<Layer name='L0' layerFunction='SIGNAL'/>"
                   "<Layer name='L1' layerFunction='DIELECTRIC'/>"
                   "<Layer name='L2' layerFunction='SIGNAL'/>"
                   "<Layer name='D' layerFunction='DRILL'><Span fromLayer='L0' toLayer='L2'/>"
                   "<SpecRef id='wall'/></Layer><Spec name='wall'><General type='MATERIAL'>"
                   "<Property name='PLATING_THICKNESS' value='1' unit='MICRON'/>"
                   "</General></Spec><Stackup><StackupGroup>";
    for (int i = 0; i < 3; ++i)
        m.raw_layout += "<StackupLayer layerOrGroupRef='L" + std::to_string(i) +
                        "' thickness='10' matDes='" + (i == 1 ? "Resin" : "Copper") + "'/>";
    m.raw_layout += "</StackupGroup></Stackup><Step name='board'><Profile>" + polygon(30) +
                    "</Profile><LayerFeature layerRef='L0'><Set>" + polygon(20) +
                    "</Set></LayerFeature>";
    if (upper)
        m.raw_layout += "<LayerFeature layerRef='L2'><Set>" + polygon(20) + "</Set></LayerFeature>";
    m.raw_layout += "<LayerFeature layerRef='D'><Set><Hole name='V' x='10' y='10' diameter='4' "
                    "platingStatus='VIA'/></Set></LayerFeature></Step></CadData></Ecad></IPC-2581>";
    return m;
}
int main() {
    const auto root = fs::temp_directory_path() /
                      ("contact-import-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(root);
    int failures = 0;
    for (bool upper : {true, false}) {
        const auto staging = root / (upper ? "closed" : "open");
        fs::create_directory(staging);
        auto result = trace::prepare_inputs(manifest(upper), staging);
        if (static_cast<bool>(result) != upper ||
            (!result &&
             result.error().reason.find("open via endpoint contact") == std::string::npos)) {
            ++failures;
            std::cerr << (result ? "unexpected acceptance" : result.error().reason) << '\n';
        }
    }
    for (const bool mismatch : {false, true}) {
        auto m = manifest(true);
        std::get<trace::DrillV1>(m.connections[0].section).diameter_um = 10;
        auto& xml = m.raw_layout;
        xml.replace(xml.find("diameter='4'"), 12, "diameter='10'");
        const auto units = xml.find("units='MICRON'");
        xml.replace(units, 14, "units='MILLIMETER'");
        const std::regex coordinates("(x|y|diameter|thickness)='([^']+)'");
        std::string converted;
        std::size_t end = 0;
        for (auto it = std::sregex_iterator(xml.begin(), xml.end(), coordinates);
             it != std::sregex_iterator();
             ++it) {
            const auto& match = *it;
            converted += xml.substr(end, static_cast<std::size_t>(match.position()) - end);
            std::ostringstream value;
            value << std::setprecision(17) << std::stod(match[2].str()) / 1000;
            converted += match[1].str() + "='" + value.str() + "'";
            end = static_cast<std::size_t>(match.position() + match.length());
        }
        xml = converted + xml.substr(end);
        const auto hole = xml.find("<Hole");
        const auto y = xml.find("y='", hole);
        const auto last = xml.find("'", y + 3);
        xml.replace(y, last - y + 1, "y='0.01005'");
        std::get<trace::DrillV1>(m.connections[0].section).center_um[1] = mismatch ? 10.06 : 10.05;
        auto staging = root / (mismatch ? "mm-mismatch" : "mm-center");
        fs::create_directory(staging);
        auto result = trace::prepare_inputs(m, staging);
        if (bool(result) == mismatch ||
            (!result && result.error().reason.find("center mismatch") == std::string::npos)) {
            ++failures;
            std::cerr << (result ? "unexpected mm acceptance" : result.error().reason) << '\n';
        }
    }
    fs::remove_all(root);
    return failures == 0 ? 0 : 1;
}
