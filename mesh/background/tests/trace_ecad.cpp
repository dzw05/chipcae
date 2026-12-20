#include "chipcae/geometry/ecad/ipc2581.hpp"
#include "chipcae/mesh/background/copper_map.hpp"
#include "chipcae/mesh/background/trace_mapping.hpp"

#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace chipcae::mesh;
namespace ecad = chipcae::geometry::ecad;

// A blind via between two pads with dielectric above and below. Use the
// actual ECAD sidecar as the volume reference, including its polygonization.
int main(int argc, char** argv) try {
    if (argc != 2)
        throw std::runtime_error("stack schema path required");
    std::string pad =
        "<Polygon><PolyBegin x='0' y='0'/><PolyStepSegment x='1000' y='0'/>"
        "<PolyStepSegment x='1000' y='1000'/><PolyStepSegment x='0' y='1000'/></Polygon>";
    std::string xml =
        "<IPC-2581><CadHeader units='MICRON'/><CadData>"
        "<Layer name='top' layerFunction='SIGNAL'/><Layer name='inner' layerFunction='SIGNAL'/>"
        "<Layer name='drill' layerFunction='DRILL'><SpecRef id='plating'/>"
        "<Span fromLayer='top' toLayer='inner'/></Layer>"
        "<Spec name='plating'><General type='MATERIAL'><Property name='PLATING_THICKNESS' "
        "value='20' unit='MICRON'/></General></Spec><Stackup><StackupGroup>";
    for (auto l : {"above", "top", "core", "inner", "below"})
        xml += "<StackupLayer layerOrGroupRef='" + std::string(l) + "' thickness='100'/>";
    xml += "</StackupGroup></Stackup><Step name='board'><Profile>" + pad +
           "</Profile>"
           "<PadStackDef name='barrel'><PadstackHoleDef name='drill' diameter='200' "
           "platingStatus='VIA'/></PadStackDef><LayerFeature layerRef='drill'><Set>"
           "<Pad padstackDefRef='barrel'><Location x='500' y='500'/></Pad></Set></LayerFeature>";
    for (auto l : {"top", "inner"})
        xml += "<LayerFeature layerRef='" + std::string(l) +
               "'><Set><Features><UserSpecial><Contour>" + pad +
               "</Contour></UserSpecial></Features></Set></LayerFeature>";
    xml += "</Step></CadData></IPC-2581>";
    std::ofstream("trace.xml") << xml;
    auto imported = ecad::read_ipc2581("trace.xml");
    if (!imported || imported.model.vias.size() != 1)
        throw std::runtime_error("via import: " + imported.error);
    for (auto& l : imported.model.layers) {
        l.material = "resin_eq";
        if (l.copper)
            l.metal = "cu";
    }
    std::string problem;
    if (!ecad::to_stack(imported.model, "trace.stack.json", "trace.polyset", &problem))
        throw std::runtime_error(problem);
    auto s = load_stack("trace.stack.json", argv[1]);
    if (!s)
        throw std::runtime_error(s.error().path + s.error().reason);
    auto poly = read_polyset("trace.polyset");
    if (!poly)
        throw std::runtime_error(poly.error().reason);
    trace::Grid grid{{0, .00047, .001}, {0, .00051, .001}, {0}};
    for (const auto& l : s.value().layers)
        grid.z.push_back(grid.z.back() + l.thickness);
    auto m = trace::map_traces(s.value(),
                               poly.value(),
                               {},
                               {{"cu", 400}, {"resin_eq", .4}},
                               grid,
                               trace::Kind::diag3,
                               xml);
    if (!m)
        throw std::runtime_error(m.error().reason);
    const auto& out = m.value();
    auto expected = copper_union_area_m2(poly.value().layers.at(2), poly.value().dbu_m) *
                    s.value().layers.at(2).thickness;
    auto relative = std::abs(out.layer_volume.at(2) / expected - 1);
    if (!(expected > 0 && relative <= 1e-12))
        throw std::runtime_error("barrel volume");
    for (size_t i = 0; i < 20; ++i) {
        bool inside = i % 5 >= 1 && i % 5 <= 3;
        if (bool(out.projection.through.at(i) & 4) != inside)
            throw std::runtime_error("via span");
    }
    std::cout << "IPC-2581 barrel volume=" << expected << " relative=" << relative << "\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
