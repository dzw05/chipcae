#include "../../../kernel/src/import_ecad_defects.hpp"
#include "chipcae/geometry/ecad/ipc2581.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace ecad = chipcae::geometry::ecad;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

void close(double actual, double expected, const std::string& message) {
    // Direct SI inputs and radii: absolute tolerance 1e-15 m, no matching tolerance change.
    require(std::isfinite(actual) && std::abs(actual - expected) <= 1e-15,
            message + " (actual=" + std::to_string(actual) +
                ", expected=" + std::to_string(expected) + ")");
}

class TemporaryDirectory {
public:
    TemporaryDirectory() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned i = 0; i < 100; ++i) {
            path_ = std::filesystem::current_path() /
                    ("via-plating-closure-" + std::to_string(stamp) + "-" + std::to_string(i));
            if (std::filesystem::create_directory(path_))
                return;
        }
        throw std::runtime_error("cannot create fixture directory beneath CTest working directory");
    }
    ~TemporaryDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

void write_file(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << text;
    out.close();
}

std::string fixture_xml() {
    // Same native Layer/Stackup/DRILL/LayerFeature organization as via_annulus/acceptance.py.
    // Two holes share a key, two diameters share a pair, and two pairs share a diameter.
    return R"(<IPC-2581><Ecad><CadHeader units="MILLIMETER"/><CadData>
<Layer name="A.Cu" layerFunction="CONDUCTOR"/>
<Layer name="DIELECTRIC_1" layerFunction="DIELPREG"/>
<Layer name="B.Cu" layerFunction="CONDUCTOR"/>
<Layer name="DIELECTRIC_2" layerFunction="DIELPREG"/>
<Layer name="C.Cu" layerFunction="CONDUCTOR"/>
<Stackup><StackupGroup name="S">
<StackupLayer layerOrGroupRef="A.Cu" thickness="0.035"/>
<StackupLayer layerOrGroupRef="DIELECTRIC_1" thickness="0.1"/>
<StackupLayer layerOrGroupRef="B.Cu" thickness="0.030"/>
<StackupLayer layerOrGroupRef="DIELECTRIC_2" thickness="0.1"/>
<StackupLayer layerOrGroupRef="C.Cu" thickness="0.040"/>
</StackupGroup></Stackup>
<Layer name="drill-ab" layerFunction="DRILL"><Span fromLayer="A.Cu" toLayer="B.Cu"/></Layer>
<Layer name="drill-bc" layerFunction="DRILL"><Span fromLayer="B.Cu" toLayer="C.Cu"/></Layer>
<Step name="board"><Profile><Polygon>
<PolyBegin x="0" y="0"/><PolyStepSegment x="10" y="0"/>
<PolyStepSegment x="10" y="5"/><PolyStepSegment x="0" y="5"/>
</Polygon></Profile>
<LayerFeature layerRef="drill-ab"><Set>
<Hole name="p1" diameter="0.3" platingStatus="VIA" x="1" y="1"/>
<Hole name="p2" diameter="0.3" platingStatus="VIA" x="3" y="1"/>
<Hole name="p3" diameter="0.5" platingStatus="VIA" x="5" y="1"/>
</Set></LayerFeature>
<LayerFeature layerRef="drill-bc"><Set>
<Hole name="p4" diameter="0.3" platingStatus="VIA" x="7" y="1"/>
</Set></LayerFeature>
</Step></CadData></Ecad></IPC-2581>)";
}

std::string fixture_map(const std::string& removed_key) {
    std::string text = R"({"copper":"copper","FR4":"fr4_eq","fr4_eq":"fr4_eq",
"layer:A.Cu":"copper","layer:B.Cu":"copper","layer:C.Cu":"copper",
"layer:DIELECTRIC_1":"fr4_eq","layer:DIELECTRIC_2":"fr4_eq",
"via_plating_thickness_source":"synthetic explicit wall")";
    const std::map<std::string, std::string> entries = {
        {"via_plating_thickness_m@A.Cu|B.Cu#0.0003", "0.000020"},
        {"via_plating_thickness_m@A.Cu|B.Cu#0.0005", "0.000025"},
        {"via_plating_thickness_m@B.Cu|C.Cu#0.0003", "0.000015"}};
    require(removed_key.empty() || entries.contains(removed_key), "unknown control key");
    for (const auto& [key, value] : entries)
        if (key != removed_key)
            text += ",\"" + key + "\":" + value;
    return text + "}";
}

struct ExpectedHole {
    std::string start, end;
    double diameter_m, wall_m, outer_m, inner_m, x_m, y_m;
    std::size_t parse_index, dielectric;
};

// Hand-derived SI expectations, independent of fixture generation and production matching.
const std::map<std::string, ExpectedHole> expected_holes = {
    {"p1", {"A.Cu", "B.Cu", 300e-6, 20e-6, 150e-6, 130e-6, 1e-3, 1e-3, 0, 1}},
    {"p2", {"A.Cu", "B.Cu", 300e-6, 20e-6, 150e-6, 130e-6, 3e-3, 1e-3, 1, 1}},
    {"p3", {"A.Cu", "B.Cu", 500e-6, 25e-6, 250e-6, 225e-6, 5e-3, 1e-3, 2, 1}},
    {"p4", {"B.Cu", "C.Cu", 300e-6, 15e-6, 150e-6, 135e-6, 7e-3, 1e-3, 3, 3}}};

template <class Hole>
void check_identity(const Hole& hole, double dbu_m) {
    require(expected_holes.contains(hole.id), "unexpected hole: " + hole.id);
    const auto& want = expected_holes.at(hole.id);
    require(hole.start_layer == want.start && hole.end_layer == want.end,
            hole.id + ": directed span changed");
    require(hole.parse_index == want.parse_index, hole.id + ": source encounter index changed");
    close(static_cast<double>(hole.position[0]) * dbu_m, want.x_m, hole.id + ": x position");
    close(static_cast<double>(hole.position[1]) * dbu_m, want.y_m, hole.id + ": y position");
}

void check_holes(const ecad::EcadModel& model,
                 const std::set<std::string>& restored,
                 const std::set<std::string>& pending) {
    require(model.vias.size() == restored.size(), "restored hole count");
    require(model.vias_missing_plating.size() == pending.size(), "pending hole count");
    std::set<std::string> actual_restored, actual_pending, all;
    for (const auto& via : model.vias) {
        require(actual_restored.insert(via.id).second, "duplicate restored name: " + via.id);
        require(all.insert(via.id).second, "duplicate source hole: " + via.id);
        check_identity(via, model.dbu_m);
        const auto& want = expected_holes.at(via.id);
        require(via.dielectric_layers == std::vector<std::size_t>{want.dielectric},
                via.id + ": crossed dielectric indices");
        require(via.plating_source == "map", via.id + ": plating source");
        require(via.plating_reference == "map:synthetic explicit wall",
                via.id + ": plating reference");
        close(via.plating_thickness_m, want.wall_m, via.id + ": selected wall");
        close(via.outer_radius_dbu * model.dbu_m, want.outer_m, via.id + ": outer radius");
        close(via.inner_radius_dbu * model.dbu_m, want.inner_m, via.id + ": inner radius");
        require(via.inner_radius_dbu > 0, via.id + ": annulus must retain a positive bore");
    }
    for (const auto& hole : model.vias_missing_plating) {
        require(actual_pending.insert(hole.id).second, "duplicate pending name: " + hole.id);
        require(all.insert(hole.id).second, "restored/pending collections overlap: " + hole.id);
        check_identity(hole, model.dbu_m);
        close(hole.diameter_dbu * model.dbu_m,
              expected_holes.at(hole.id).diameter_m,
              hole.id + ": pending diameter");
    }
    require(actual_restored == restored, "exact restored ID set");
    require(actual_pending == pending, "exact pending ID set");
    require(all == std::set<std::string>{"p1", "p2", "p3", "p4"}, "source hole conservation");
}

struct ExpectedMissing {
    std::string defect_id;
    double count;
};
using Missing = std::map<std::string, ExpectedMissing>;

void check_missing(const ecad::EcadModel& model, const Missing& expected) {
    std::set<std::string> summaries;
    for (const auto& entry : model.report.unsupported) {
        if (!entry.element.starts_with("ViaPlatingMissing:"))
            continue;
        require(summaries.insert(entry.element).second, "duplicate missing summary");
        require(entry.code == "IMPORT_UNSUPPORTED_ELEMENT", "missing summary code");
    }
    std::set<std::string> expected_summaries;
    std::map<std::string, double> expected_defects;
    for (const auto& [summary, missing] : expected) {
        expected_summaries.insert(summary);
        require(expected_defects.emplace(missing.defect_id, missing.count).second,
                "expected summaries must map one-to-one to defects");
    }
    require(summaries == expected_summaries, "exact missing-plating summary set");
    const auto defects = chipcae::importer::ecad_defects::board_defects(model.report, false);
    std::set<std::string> ids;
    for (const auto& defect : defects) {
        if (!defect.defect_id.starts_with("board/via_plating_missing/")) {
            require(defect.tier != chipcae::geometry::Tier::B, "unexpected B-tier defect");
            continue;
        }
        require(ids.insert(defect.defect_id).second, "duplicate missing-plating defect");
        require(expected_defects.contains(defect.defect_id), "unexpected missing-plating defect");
        require(defect.tier == chipcae::geometry::Tier::B, "missing plating must be B tier");
        require(defect.kind == "IMPORT_UNSUPPORTED_ELEMENT", "missing-plating defect kind");
        // Defect::size is count-valued floating point; collection sizes above are exact.
        require(std::isfinite(defect.size) &&
                    std::abs(defect.size - expected_defects.at(defect.defect_id)) <= 1e-12,
                defect.defect_id + ": missing hole count");
    }
    require(ids.size() == expected_defects.size(), "summary/production defect correspondence");
}

struct Scenario {
    std::string name, removed_key;
    std::set<std::string> restored, pending;
    Missing missing;
};

void run_scenario(const std::filesystem::path& input,
                  const std::filesystem::path& mapping,
                  const Scenario& scene) {
    // Always reread native XML: no span edits and no reuse of a previously mapped model.
    auto imported = ecad::read_ipc2581(input);
    require(static_cast<bool>(imported), "read_ipc2581: " + imported.error);
    auto& model = imported.model;
    require(model.layers.size() == 5, "fixture must retain three copper and two dielectric layers");
    const std::array<std::string, 5> layers = {
        "A.Cu", "DIELECTRIC_1", "B.Cu", "DIELECTRIC_2", "C.Cu"};
    const std::array<double, 5> thicknesses = {35e-6, 100e-6, 30e-6, 100e-6, 40e-6};
    for (std::size_t i = 0; i < layers.size(); ++i) {
        require(model.layers[i].name == layers[i], "native stack order");
        require(model.layers[i].copper == (i % 2 == 0), "native stack copper/dielectric roles");
        close(model.layers[i].thickness_m, thicknesses[i], "native layer thickness");
    }
    check_holes(model, {}, {"p1", "p2", "p3", "p4"});
    check_missing(model,
                  {{"ViaPlatingMissing:A.Cu:B.Cu:3", {"board/via_plating_missing/A.Cu-B.Cu", 3}},
                   {"ViaPlatingMissing:B.Cu:C.Cu:1", {"board/via_plating_missing/B.Cu-C.Cu", 1}}});
    write_file(mapping, fixture_map(scene.removed_key));
    std::string error;
    const bool applied = ecad::apply_material_map(model, mapping, &error);
    require(applied, "apply_material_map must succeed, including partial coverage: " + error);
    check_holes(model, scene.restored, scene.pending);
    check_missing(model, scene.missing);
    std::cout << "PASS " << scene.name << ": restored=" << model.vias.size()
              << " pending=" << model.vias_missing_plating.size() << '\n';
}
} // namespace

int main() {
    try {
        const TemporaryDirectory temporary;
        const auto input = temporary.path() / "board.xml";
        write_file(input, fixture_xml());
        const std::vector<Scenario> scenarios = {
            {"complete diameter-only map", "", {"p1", "p2", "p3", "p4"}, {}, {}},
            {"same-pair diameter key removed",
             "via_plating_thickness_m@A.Cu|B.Cu#0.0003",
             {"p3", "p4"},
             {"p1", "p2"},
             {{"ViaPlatingMissing:A.Cu:B.Cu:2", {"board/via_plating_missing/A.Cu-B.Cu", 2}}}},
            {"other-pair key removed",
             "via_plating_thickness_m@B.Cu|C.Cu#0.0003",
             {"p1", "p2", "p3"},
             {"p4"},
             {{"ViaPlatingMissing:B.Cu:C.Cu:1", {"board/via_plating_missing/B.Cu-C.Cu", 1}}}}};
        for (const auto& scene : scenarios) {
            try {
                run_scenario(input, temporary.path() / "map.json", scene);
            } catch (const std::exception& error) {
                throw std::runtime_error(scene.name + ": " + error.what());
            }
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
