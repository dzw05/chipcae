#include "chipcae/geometry/ecad/ipc2581.hpp"
#include "ipc2581_stream.hpp"
#include "soldermask_opening_internal.hpp"
#include "via_rings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <numbers>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace ecad = chipcae::geometry::ecad;
namespace detail = ecad::detail;
namespace fs = std::filesystem;

void require(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}
// Physical quantities: absolute 1e-10 plus relative 5.5e-6, as in the existing API test.
bool close(double actual, double expected) {
    return std::isfinite(actual) && std::isfinite(expected) &&
           std::abs(actual - expected) <= 1e-10 + 5.5e-6 * std::abs(expected);
}
void same_number(double actual, double expected, const std::string& message) {
    require(std::isfinite(actual) && std::isfinite(expected) &&
                std::abs(actual - expected) <= 1e-12,
            message);
}
struct Temporary {
    fs::path root;
    Temporary() {
        std::random_device random;
        do {
            root = fs::current_path() / ("ipc-via-fraction-skip-" + std::to_string(random()));
        } while (!fs::create_directory(root));
    }
    ~Temporary() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};
std::string read_text(const fs::path& path) {
    std::ifstream in(path);
    require(bool(in), "cannot read " + path.string());
    return {std::istreambuf_iterator<char>(in), {}};
}
void write(const fs::path& path, const std::string& text) {
    std::ofstream out(path);
    out << text;
    out.close();
    require(out.good(), "cannot write " + path.string());
}
void replace(std::string& text,
             const std::string& from,
             const std::string& to,
             std::size_t expected = 1) {
    std::size_t count = 0, pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, from.size(), to);
        pos += to.size();
        ++count;
    }
    require(count == expected, "synthetic fixture replacement count: " + from);
}
const std::string base =
    R"("copper":"copper","FR4":"fr4_eq","fr4_eq":"fr4_eq","layer:F.Cu":"copper","layer:B.Cu":"copper","layer:DIELECTRIC_1":"fr4_eq")";
const std::string plating =
    R"(,"via_plating_thickness_m@F.Cu|B.Cu#0.0005":0.00003,"via_plating_thickness_source":"fraction skip fixture")";
const std::string span = R"(<Span fromLayer="F.Cu" toLayer="B.Cu"/>)";

struct Pair {
    ecad::EcadModel full, exported;
    detail::SoldermaskOpeningContext context;
    explicit Pair(const fs::path& input) {
        auto a = ecad::read_ipc2581(input);
        auto b = detail::read_ipc2581_openings(input, context);
        require(bool(a), "public read: " + a.error);
        require(bool(b), "export read: " + b.error);
        full = std::move(a.model);
        exported = std::move(b.model);
    }
    void map(const fs::path& input) {
        std::string error;
        require(ecad::apply_material_map(full, input, &error), "public map: " + error);
        require(detail::apply_material_map_ipc_export(exported, input, &error),
                "export map: " + error);
    }
};
std::vector<std::string> diagnostics(const ecad::EcadModel& model) {
    std::vector<std::string> result;
    for (const auto& entry : model.report.unsupported)
        result.push_back(entry.element);
    return result;
}
void same_polygons(const std::vector<ecad::Polygon>& a, const std::vector<ecad::Polygon>& b) {
    require(a.size() == b.size(), "polygon count changed");
    for (std::size_t i = 0; i < a.size(); ++i)
        require(a[i].points == b[i].points, "integer polygon coordinates/order changed");
}
void same_layer(const ecad::EcadLayer& a, const ecad::EcadLayer& b) {
    require(a.name == b.name && a.material == b.material && a.function == b.function &&
                a.copper == b.copper && a.metal == b.metal,
            "layer order/material metadata changed: " + a.name + " [" + a.material + "," + a.metal +
                "] / " + b.name + " [" + b.material + "," + b.metal + "]");
    same_number(a.thickness_m, b.thickness_m, "layer thickness changed");
    same_polygons(a.polygons, b.polygons);
}
// Catch policy plumbing that accidentally drops geometry, provenance, candidates or diagnostics.
void same_model(const ecad::EcadModel& a, const ecad::EcadModel& b) {
    require(a.id == b.id && a.outline.points == b.outline.points &&
                a.layers.size() == b.layers.size(),
            "model identity/outline/layer count changed");
    same_number(a.dbu_m, b.dbu_m, "model grid changed");
    for (std::size_t i = 0; i < a.layers.size(); ++i)
        same_layer(a.layers[i], b.layers[i]);
    require(a.omitted_masks.size() == b.omitted_masks.size(), "omitted masks changed");
    for (std::size_t i = 0; i < a.omitted_masks.size(); ++i) {
        require(a.omitted_masks[i].position == b.omitted_masks[i].position,
                "mask capture position changed");
        same_layer(a.omitted_masks[i].layer, b.omitted_masks[i].layer);
    }
    require(a.report.unsupported.size() == b.report.unsupported.size(), "diagnostic count changed");
    for (std::size_t i = 0; i < a.report.unsupported.size(); ++i) {
        const auto& x = a.report.unsupported[i];
        const auto& y = b.report.unsupported[i];
        require(x.code == y.code && x.element == y.element && x.line == y.line &&
                    x.context == y.context,
                "diagnostic fields/source order changed");
    }
    require(a.vias.size() == b.vias.size(), "modeled via count changed");
    for (std::size_t i = 0; i < a.vias.size(); ++i) {
        const auto& x = a.vias[i];
        const auto& y = b.vias[i];
        require(x.id == y.id && x.padstack == y.padstack && x.start_layer == y.start_layer &&
                    x.end_layer == y.end_layer && x.position == y.position &&
                    x.parse_index == y.parse_index && x.dielectric_layers == y.dielectric_layers &&
                    x.plating_source == y.plating_source &&
                    x.plating_reference == y.plating_reference,
                "via identity/order/span/provenance changed");
        same_number(x.outer_radius_dbu, y.outer_radius_dbu, "outer radius changed");
        same_number(x.inner_radius_dbu, y.inner_radius_dbu, "inner radius changed");
        same_number(x.plating_thickness_m, y.plating_thickness_m, "plating thickness changed");
        same_number(x.slot_length_dbu, y.slot_length_dbu, "slot length changed");
        same_number(x.slot_angle_rad, y.slot_angle_rad, "slot angle changed");
    }
    require(a.vias_missing_plating.size() == b.vias_missing_plating.size(),
            "pending count changed");
    for (std::size_t i = 0; i < a.vias_missing_plating.size(); ++i) {
        const auto& x = a.vias_missing_plating[i];
        const auto& y = b.vias_missing_plating[i];
        require(x.id == y.id && x.start_layer == y.start_layer && x.end_layer == y.end_layer &&
                    x.position == y.position && x.parse_index == y.parse_index,
                "pending identity/order/span changed");
        same_number(x.diameter_dbu, y.diameter_dbu, "pending diameter changed");
        same_number(x.slot_length_dbu, y.slot_length_dbu, "pending slot length changed");
        same_number(x.slot_angle_rad, y.slot_angle_rad, "pending slot angle changed");
    }
}
void same_rings(const Pair& pair, const std::vector<std::size_t>& counts) {
    const auto a = detail::build_via_rings(pair.full);
    const auto b = detail::build_via_rings(pair.exported);
    require(a.size() == counts.size() && b.size() == counts.size(), "ring layer count");
    for (std::size_t i = 0; i < counts.size(); ++i) {
        const auto& x = a[i];
        const auto& y = b[i];
        require(x.count == counts[i] && y.count == counts[i], "ring shell count");
        require(x.metal == y.metal && x.mixed_metal == y.mixed_metal &&
                    x.file_source == y.file_source && x.map_source == y.map_source &&
                    x.references == y.references &&
                    x.thickness_m.has_value() == y.thickness_m.has_value(),
                "ring metal/source/references changed");
        if (x.thickness_m)
            same_number(*x.thickness_m, *y.thickness_m, "ring thickness changed");
        same_polygons(x.polygons, y.polygons);
        require(x.deviations.size() == y.deviations.size(), "ring deviation count changed");
        for (std::size_t j = 0; j < x.deviations.size(); ++j) {
            require(x.deviations[j].n == y.deviations[j].n, "ring discretization changed");
            same_number(x.deviations[j].radius_m, y.deviations[j].radius_m, "ring radius changed");
            same_number(x.deviations[j].max_deviation_m,
                        y.deviations[j].max_deviation_m,
                        "ring approximation deviation changed");
        }
        if (counts[i]) {
            require(!x.mixed_metal && x.polygons.size() == 2 * counts[i] && x.file_source,
                    "expected unmixed annular copper shells with file provenance");
            const bool mapped = pair.full.vias.size() > 3;
            require(x.map_source == mapped, "ring map provenance missing");
            require(x.references == (mapped ? std::vector<std::string>{"file:plating",
                                                                       "map:fraction skip fixture"}
                                            : std::vector<std::string>{"file:plating"}),
                    "ring references must remain sorted and complete");
        }
    }
}
void cell_equal(const ecad::ViaFraction& a, const ecad::ViaFraction& b) {
    require(a.layer == b.layer && a.via_count == b.via_count, "cell layer/count changed");
    for (std::size_t axis = 0; axis < 2; ++axis) {
        same_number(a.lower[axis], b.lower[axis], "cell lower bound changed");
        same_number(a.upper[axis], b.upper[axis], "cell upper bound changed");
    }
    same_number(a.fraction, b.fraction, "cell fraction changed");
}
void public_cell(const ecad::EcadModel& model, std::size_t count, std::size_t layer = 1) {
    require(model.via_fractions.size() == 1, "public model must have exactly one automatic cell");
    const auto& cell = model.via_fractions.front();
    require(cell.layer == layer && cell.via_count == count && std::isfinite(cell.fraction) &&
                cell.fraction > 0 && cell.fraction <= 1,
            "public automatic cell must contain every via and a valid fraction");
    std::vector<ecad::ViaFraction> explicit_cells(1);
    explicit_cells[0].layer = layer;
    explicit_cells[0].lower = cell.lower;
    explicit_cells[0].upper = cell.upper;
    require(ecad::rasterize_vias(model, explicit_cells),
            "public explicit-cell rasterization failed");
    cell_equal(cell, explicit_cells[0]);
}
void no_round_cells(const ecad::EcadModel& model, const std::string& stage) {
    require(model.via_fractions.empty(),
            "IPC export " + stage +
                " must skip automatic round-via fractions (expected 0 cells, got " +
                std::to_string(model.via_fractions.size()) + ")");
}
void fixture_vias(const ecad::EcadModel& model, std::size_t count, std::size_t pending) {
    require(model.vias.size() == count && model.vias_missing_plating.size() == pending,
            "fixture modeled/pending via counts");
    const std::array<std::array<double, 2>, 5> positions = {
        {{0, .001}, {.002, .001}, {.004, .001}, {0, .004}, {.002, .004}}};
    for (std::size_t i = 0; i < count; ++i) {
        const auto& v = model.vias[i];
        require(v.id == "#" + std::to_string(i) && v.parse_index == i &&
                    v.padstack == (i < 3 ? "via" : "") && v.start_layer == "F.Cu" &&
                    v.end_layer == "B.Cu" && v.dielectric_layers == std::vector<std::size_t>{1},
                "fixture via ID/order/padstack/span/layer index");
        require(v.plating_source == (i < 3 ? "file" : "map") &&
                    v.plating_reference == (i < 3 ? "file:plating" : "map:fraction skip fixture"),
                "fixture plating source/reference");
        require(close(v.outer_radius_dbu * model.dbu_m, 2.5e-4) &&
                    close(v.inner_radius_dbu * model.dbu_m, i < 3 ? 2.3e-4 : 2.2e-4) &&
                    close(v.plating_thickness_m, i < 3 ? 2e-5 : 3e-5),
                "fixture annular radii/wall thickness");
        for (std::size_t axis = 0; axis < 2; ++axis)
            require(close(v.position[axis] * model.dbu_m, positions[i][axis]),
                    "fixture via position");
    }
}
void read_stage(const fs::path& input) {
    Pair pair(input);
    fixture_vias(pair.full, 3, 2);
    fixture_vias(pair.exported, 3, 2);
    same_model(pair.full, pair.exported);
    require(diagnostics(pair.full) == std::vector<std::string>{"ViaPlatingMissing:F.Cu:B.Cu:2"},
            "initial exact missing-plating summary");
    public_cell(pair.full, 3);
    same_rings(pair, {0, 3, 0});
    std::cout << "read: public cells=" << pair.full.via_fractions.size()
              << ", IPC export cells=" << pair.exported.via_fractions.size() << '\n';
    no_round_cells(pair.exported, "read");
}
void map_stage(const fs::path& input, const fs::path& map) {
    Pair pair(input);
    // Start with independently read models; never clear the export fractions in a test.
    pair.map(map);
    const bool skipped_after_first_map = pair.exported.via_fractions.empty();
    fixture_vias(pair.full, 5, 0);
    fixture_vias(pair.exported, 5, 0);
    same_model(pair.full, pair.exported);
    require(diagnostics(pair.full).empty(), "full map must remove missing summaries");
    public_cell(pair.full, 5);
    same_rings(pair, {0, 5, 0});
    const auto once = pair.exported;
    pair.map(map);
    fixture_vias(pair.exported, 5, 0);
    require(diagnostics(once) == diagnostics(pair.exported), "repeated map added diagnostics");
    same_model(pair.full, pair.exported);
    public_cell(pair.full, 5);
    no_round_cells(pair.exported, "map restoration");
    require(skipped_after_first_map, "first map restoration must skip automatic round-via cells");
}
void missing_map(const fs::path& input, const fs::path& dir) {
    Pair pair(input);
    const auto map = dir / "no-plating.json";
    write(map, "{" + base + "}");
    pair.map(map);
    fixture_vias(pair.full, 3, 2);
    fixture_vias(pair.exported, 3, 2);
    same_model(pair.full, pair.exported);
    require(diagnostics(pair.full) == std::vector<std::string>{"ViaPlatingMissing:F.Cu:B.Cu:2"},
            "missing map must preserve exact summary");
    public_cell(pair.full, 3);
    same_rings(pair, {0, 3, 0});
    no_round_cells(pair.exported, "without plating map");
}
void partial_map(std::string xml, const fs::path& dir, const fs::path& map) {
    replace(xml,
            "<Step name=\"board\">",
            "<Layer name=\"drill-reversed\" layerFunction=\"DRILL\"><Span fromLayer=\"B.Cu\" "
            "toLayer=\"F.Cu\"/></Layer><Step name=\"board\">");
    replace(
        xml,
        R"(<Pad padstackDefRef="via"><Location x="2" y="4"/></Pad>)",
        R"(</Set></LayerFeature><LayerFeature layerRef="drill-reversed"><Set><Pad padstackDefRef="via"><Location x="2" y="4"/></Pad>)");
    const auto input = dir / "partial.xml";
    write(input, xml);
    Pair pair(input);
    pair.map(map);
    const bool skipped_after_first_map = pair.exported.via_fractions.empty();
    fixture_vias(pair.full, 4, 1);
    fixture_vias(pair.exported, 4, 1);
    same_model(pair.full, pair.exported);
    require(diagnostics(pair.full) == std::vector<std::string>{"ViaPlatingMissing:B.Cu:F.Cu:1"},
            "partial map exact remaining directed summary");
    const auto& pending = pair.exported.vias_missing_plating.front();
    require(pending.id == "#4" && pending.parse_index == 4 && pending.start_layer == "B.Cu" &&
                pending.end_layer == "F.Cu",
            "partial map must preserve reversed candidate");
    const auto once = pair.exported;
    pair.map(map);
    fixture_vias(pair.exported, 4, 1);
    require(diagnostics(once) == diagnostics(pair.exported),
            "repeated partial map added diagnostics");
    require(pair.exported.vias_missing_plating.front().id == "#4" &&
                pair.exported.vias_missing_plating.front().parse_index == 4,
            "repeated partial map changed remaining candidate");
    same_model(pair.full, pair.exported);
    public_cell(pair.full, 4);
    same_rings(pair, {0, 4, 0});
    no_round_cells(pair.exported, "partial/repeated map");
    require(skipped_after_first_map,
            "first partial restoration must skip automatic round-via cells");
}

// Two dielectric layers: a through round hole crosses both; two coincident slots
// cross only DIELECTRIC_1. The round hole is disjoint from the slots.
std::string mixed_board(bool file_plating) {
    const std::string ref = file_plating ? "<SpecRef id=\"plating\"/>" : "";
    return R"XML(<IPC-2581><Ecad><CadHeader units="MILLIMETER"/><CadData>
<Layer name="F.Cu" layerFunction="CONDUCTOR"/>
<Layer name="DIELECTRIC_1" layerFunction="DIELPREG"/>
<Layer name="M.Cu" layerFunction="CONDUCTOR"/>
<Layer name="DIELECTRIC_2" layerFunction="DIELPREG"/>
<Layer name="B.Cu" layerFunction="CONDUCTOR"/>
<Layer name="all" layerFunction="DRILL"><Span fromLayer="F.Cu" toLayer="B.Cu"/>)XML" +
           ref +
           R"XML(</Layer><Layer name="short" layerFunction="ROUT"><Span fromLayer="F.Cu" toLayer="M.Cu"/>)XML" +
           ref +
           R"XML(</Layer><Spec name="plating"><General type="MATERIAL">
<Property name="PLATING_THICKNESS" value="0.02" unit="MILLIMETER"/></General></Spec>
<Stackup><StackupGroup name="S">
<StackupLayer layerOrGroupRef="F.Cu" thickness="0.035"/>
<StackupLayer layerOrGroupRef="DIELECTRIC_1" thickness="0.1"/>
<StackupLayer layerOrGroupRef="M.Cu" thickness="0.035"/>
<StackupLayer layerOrGroupRef="DIELECTRIC_2" thickness="0.1"/>
<StackupLayer layerOrGroupRef="B.Cu" thickness="0.035"/>
</StackupGroup></Stackup><Step name="board"><Profile><Polygon>
<PolyBegin x="0" y="0"/><PolyStepSegment x="12" y="0"/>
<PolyStepSegment x="12" y="5"/><PolyStepSegment x="0" y="5"/>
</Polygon></Profile><LayerFeature layerRef="all"><Set>
<Hole name="round" diameter="0.5" platingStatus="PLATED" x="2" y="2"/>
</Set></LayerFeature><LayerFeature layerRef="short"><Set>
<SlotCavity name="slot1" platingStatus="PLATED"><Location x="8" y="2"/>
<Oval width="1" height="0.5"/></SlotCavity>
<SlotCavity name="slot2" platingStatus="PLATED"><Location x="8" y="2"/>
<Oval width="1" height="0.5"/></SlotCavity>
</Set></LayerFeature></Step></CadData></Ecad></IPC-2581>)XML";
}

void mixed_slots(const fs::path& dir, bool file_plating) {
    const auto input = dir / (file_plating ? "slots-file.xml" : "slots-map.xml");
    const auto map = dir / "slots-map.json";
    write(input, mixed_board(file_plating));
    write(
        map,
        "{" + base +
            R"(,"layer:M.Cu":"copper","layer:DIELECTRIC_2":"fr4_eq","via_plating_thickness_m":0.00002,"via_plating_thickness_source":"fraction skip fixture"})");
    Pair pair(input);
    if (!file_plating) {
        require(pair.full.vias.empty() && pair.full.vias_missing_plating.size() == 3 &&
                    pair.full.via_fractions.empty() && pair.exported.via_fractions.empty(),
                "all-pending mixed-layer fixture must start without cells");
        pair.map(map);
    }
    same_model(pair.full, pair.exported);
    require(pair.full.vias.size() == 3 && pair.full.vias_missing_plating.empty(),
            "mixed layer must contain round hole and both slots");
    require(pair.full.vias[0].dielectric_layers == std::vector<std::size_t>{1, 3} &&
                pair.full.vias[1].dielectric_layers == std::vector<std::size_t>{1} &&
                pair.full.vias[2].dielectric_layers == std::vector<std::size_t>{1},
            "mixed input layer crossings");
    require(pair.full.via_fractions.size() == 2 && pair.full.via_fractions[0].layer == 1 &&
                pair.full.via_fractions[1].layer == 3 && pair.full.via_fractions[1].via_count == 1,
            "public mixed model must retain both automatic cells in layer order");
    const auto found = std::find_if(pair.exported.via_fractions.begin(),
                                    pair.exported.via_fractions.end(),
                                    [](const auto& cell) { return cell.layer == 1; });
    require(found != pair.exported.via_fractions.end(),
            "export must retain slot-bearing layer cell");
    cell_equal(pair.full.via_fractions[0], *found);
    require(found->via_count == 3, "slot-layer cell must count round hole and duplicate slots");
    require(close(found->lower[0] * pair.full.dbu_m, .00175) &&
                close(found->upper[0] * pair.full.dbu_m, .0085) &&
                close(found->lower[1] * pair.full.dbu_m, .00175) &&
                close(found->upper[1] * pair.full.dbu_m, .00225),
            "mixed-layer bounding box");
    const double ring_mm2 = std::numbers::pi * (.25 * .25 - .23 * .23);
    const double expected_mm2 = 2 * ring_mm2 + 2 * .5 * .02;
    const double actual_mm2 = found->fraction * 6.75 * .5;
    require(std::abs(actual_mm2 - expected_mm2) <= 1e-4 * expected_mm2,
            "slot union must count coincident walls once and include the disjoint round hole");
    const auto a = detail::build_via_rings(pair.full), b = detail::build_via_rings(pair.exported);
    require(a.size() == 5 && b.size() == 5 && a[1].count == 3 && a[3].count == 1 &&
                b[1].count == 3 && b[3].count == 1,
            "mixed layer copper shell counts");
    for (std::size_t i = 0; i < a.size(); ++i) {
        same_polygons(a[i].polygons, b[i].polygons);
        require(a[i].references == b[i].references && a[i].mixed_metal == b[i].mixed_metal,
                "slot/ring references or mixed-metal flag changed");
    }
    require(pair.exported.via_fractions.size() == 1,
            "IPC export must retain only the slot-bearing layer (expected 1 cell, got " +
                std::to_string(pair.exported.via_fractions.size()) + ")");
}

void round_boundaries(const std::string& original,
                      const fs::path& dir,
                      const fs::path& map,
                      const std::string& scenario) {
    auto xml = original;
    if (scenario == "file-only") {
        replace(xml,
                "<LayerFeature layerRef=\"drill-missing\"><Set><Pad "
                "padstackDefRef=\"via\"><Location x=\"0\" y=\"4\"/></Pad><Pad "
                "padstackDefRef=\"via\"><Location x=\"2\" y=\"4\"/></Pad></Set></LayerFeature>",
                "");
    } else if (scenario == "all-pending") {
        replace(xml, "<SpecRef id=\"plating\"/>", "");
    } else if (scenario == "no-holes") {
        replace(xml, R"(<Pad padstackDefRef="via"><Location x="0" y="1"/></Pad>)", "");
        replace(xml, R"(<Pad padstackDefRef="via"><Location x="2" y="1"/></Pad>)", "");
        replace(xml, R"(<Pad padstackDefRef="via"><Location x="4" y="1"/></Pad>)", "");
        replace(xml, R"(<Pad padstackDefRef="via"><Location x="0" y="4"/></Pad>)", "");
        replace(xml, R"(<Pad padstackDefRef="via"><Location x="2" y="4"/></Pad>)", "");
    } else if (scenario == "same-layer") {
        replace(xml, span, R"(<Span fromLayer="F.Cu" toLayer="F.Cu"/>)", 2);
    } else if (scenario == "no-dielectric") {
        replace(xml, R"(<Layer name="DIELECTRIC_1" layerFunction="DIELPREG"/>)", "");
        replace(xml,
                R"(<StackupLayer layerOrGroupRef="DIELECTRIC_1" thickness="0.1"></StackupLayer>)",
                "");
    } else {
        throw std::runtime_error("unknown boundary scenario");
    }
    const auto input = dir / (scenario + ".xml");
    write(input, xml);
    Pair pair(input);
    same_model(pair.full, pair.exported);
    if (scenario == "file-only") {
        require(pair.full.vias.size() == 3 && pair.full.vias_missing_plating.empty(),
                "pure file plating counts");
        public_cell(pair.full, 3);
        no_round_cells(pair.exported, "pure file plating");
        return;
    }
    if (scenario == "all-pending") {
        require(pair.full.vias.empty() && pair.full.vias_missing_plating.size() == 5 &&
                    pair.full.via_fractions.empty() && pair.exported.via_fractions.empty(),
                "all-pending round input must start without automatic cells");
        pair.map(map);
        require(pair.full.vias.size() == 5 && pair.full.vias_missing_plating.empty(),
                "all-pending round map must restore every hole");
        same_model(pair.full, pair.exported);
        public_cell(pair.full, 5);
        for (const auto& v : pair.exported.vias)
            require(v.plating_source == "map" &&
                        v.plating_reference == "map:fraction skip fixture" &&
                        close(v.plating_thickness_m, 3e-5),
                    "all-pending mapped source/thickness");
        no_round_cells(pair.exported, "all-pending restoration");
        return;
    }
    const auto boundary_map = dir / (scenario + ".json");
    write(
        boundary_map,
        "{" + base +
            R"(,"copper_base":"fr4_eq","via_plating_thickness_m":0.00003,"via_plating_thickness_source":"fraction skip fixture"})");
    pair.map(boundary_map);
    same_model(pair.full, pair.exported);
    require(pair.full.vias.size() == (scenario == "no-holes" ? 0 : 5) &&
                pair.full.vias_missing_plating.empty(),
            "degenerate-span modeled/pending counts");
    require(pair.full.via_fractions.empty() && pair.exported.via_fractions.empty(),
            "no holes/no dielectric/same-layer span must have no automatic cells");
    for (const auto& v : pair.full.vias)
        require(v.dielectric_layers.empty(), "degenerate-span vias must cross no dielectric");
    for (const auto& rings : detail::build_via_rings(pair.exported))
        require(rings.count == 0 && rings.polygons.empty(), "degenerate-span copper must be empty");
}

void slot_error(const fs::path& dir) {
    const auto input = dir / "slot-error.xml";
    write(input, mixed_board(true));
    Pair pair(input);
    for (const auto policy :
         {detail::ViaFractionPolicy::FullModel, detail::ViaFractionPolicy::IpcFileExport}) {
        auto model = policy == detail::ViaFractionPolicy::FullModel ? pair.full : pair.exported;
        model.vias[1].slot_length_dbu = std::numeric_limits<double>::max();
        std::string error;
        require(!detail::rebuild_via_fractions(model, &error, policy),
                "both rebuild policies must reject unrepresentable slot geometry");
        require(error == "via slot exceeds representable polyset range",
                "slot geometry error must propagate unchanged: " + error);
    }
}

void mask_indices(std::string xml, const fs::path& dir) {
    replace(xml,
            "<Layer name=\"F.Cu\"",
            "<Layer name=\"F.Mask\" layerFunction=\"SOLDERMASK\"/><Layer name=\"F.Cu\"");
    replace(
        xml,
        "<StackupGroup name=\"S\">",
        "<StackupGroup name=\"S\"><StackupLayer layerOrGroupRef=\"F.Mask\" thickness=\"0.02\"/>");
    const auto input = dir / "masks.xml", map = dir / "masks.json";
    write(input, xml);
    write(map, "{" + base + plating + R"(,"layer:F.Mask":"fr4_eq"})");
    Pair pair(input);
    require(pair.full.layers.size() == 3 && pair.full.omitted_masks.size() == 1,
            "mask must start omitted");
    for (const auto* model : {&pair.full, &pair.exported})
        for (const auto& v : model->vias)
            require(v.dielectric_layers == std::vector<std::size_t>{1} &&
                        model->layers[1].name == "DIELECTRIC_1",
                    "pre-mask crossed index/name");
    std::string error;
    require(ecad::restore_solder_masks(pair.full, map, &error), error);
    require(detail::restore_solder_masks_openings(pair.exported, map, pair.context, &error), error);
    public_cell(pair.full, 3, 2);
    for (const auto* model : {&pair.full, &pair.exported})
        for (const auto& via : model->vias)
            require(via.dielectric_layers == std::vector<std::size_t>{2} &&
                        model->layers[2].name == "DIELECTRIC_1",
                    "mask restore must remap existing via indices before mapping");
    const bool skipped_after_restore = pair.exported.via_fractions.empty();
    pair.map(map);
    same_model(pair.full, pair.exported);
    require(pair.full.layers.size() == 4 && pair.full.layers[0].name == "F.Mask" &&
                pair.full.layers[2].name == "DIELECTRIC_1",
            "mask insertion layer order: count=" + std::to_string(pair.full.layers.size()) +
                ", captured material=" + pair.full.omitted_masks[0].layer.material);
    for (const auto* model : {&pair.full, &pair.exported})
        for (const auto& v : model->vias)
            require(v.dielectric_layers == std::vector<std::size_t>{2} &&
                        model->layers[v.dielectric_layers[0]].name == "DIELECTRIC_1",
                    "restored mask must remap file and map via indices by layer name");
    public_cell(pair.full, 5, 2);
    no_round_cells(pair.exported, "after mask insertion and map");
    require(skipped_after_restore, "mask restore must preserve the absence of round-via cells");
}

void alternating(const fs::path& input, const std::string& xml) {
    bool export_empty = true;
    for (int i = 0; i < 3; ++i) {
        detail::SoldermaskOpeningContext context;
        const auto exported = detail::read_ipc2581_openings(input, context);
        require(bool(exported), exported.error);
        export_empty = export_empty && exported.model.via_fractions.empty();
        const auto full = ecad::read_ipc2581(input);
        require(bool(full), full.error);
        public_cell(full.model, 3);
        detail::Ipc2581StreamParser parser;
        // Exercise fragmented Expat feeds rather than another file wrapper.
        for (std::size_t offset = 0; offset < xml.size(); offset += 17)
            require(parser.feed(std::string_view(xml).substr(offset, 17)), "stream feed failed");
        const auto streamed = parser.finish();
        require(bool(streamed), streamed.error);
        same_model(full.model, streamed.model);
        public_cell(streamed.model, 3);
    }
    require(export_empty,
            "alternating export reads must skip cells without leaking into public/stream reads");
}

void mapping_errors(const fs::path& input, const fs::path& dir) {
    const std::vector<std::pair<std::string, std::string>> cases = {
        {R"(,"via_plating_thickness_m@F.Cu|B.Cu#0.0005":0.0003)",
         "invalid material map: via plating thickness >= hole radius: via #3 key "
         "via_plating_thickness_m@F.Cu|B.Cu#0.0005"},
        {R"(,"via_plating_thickness_m@F.Cu|B.Cu#0.0006":0.00003)",
         "invalid material map: via diameter key matches no hole: "
         "via_plating_thickness_m@F.Cu|B.Cu#0.0006"},
        {R"(,"via_plating_thickness_m@F.Cu|B.Cu#0.0005":0.00003,"via_plating_thickness_m@F.Cu|B.Cu#0.0005000001":0.00003)",
         "invalid material map: multiple via_plating_thickness_m keys match via #0: "
         "via_plating_thickness_m@F.Cu|B.Cu#0.0005, "
         "via_plating_thickness_m@F.Cu|B.Cu#0.0005000001"}};
    const auto map = dir / "invalid-map.json";
    for (const auto& [keys, expected] : cases) {
        Pair pair(input);
        write(map,
              "{" + base + keys + R"(,"via_plating_thickness_source":"fraction skip fixture"})");
        std::string public_error, private_error;
        require(!ecad::apply_material_map(pair.full, map, &public_error) &&
                    !detail::apply_material_map_ipc_export(pair.exported, map, &private_error),
                "both map paths must reject invalid plating mappings");
        require(public_error == expected && private_error == expected,
                "mapping error/priority changed: " + public_error + " / " + private_error);
        same_model(pair.full, pair.exported);
    }
}
} // namespace

int main() {
    try {
        Temporary temporary;
        const auto input = fs::path(CHIPCAE_SOURCE_DIR) /
                           "tests/integration/ecad/data/kicad_like/via_plating_mixed.xml";
        const auto xml = read_text(input);
        const auto map = temporary.root / "map.json";
        write(map, "{" + base + plating + "}");
        std::size_t failures = 0, executed = 0;
        const auto run = [&](const std::string& name, const std::function<void()>& test) {
            ++executed;
            try {
                test();
                std::cout << "PASS " << name << '\n';
            } catch (const std::exception& error) {
                ++failures;
                std::cerr << "FAIL " << name << ": " << error.what() << '\n';
            }
        };
        run("file-plating read", [&] { read_stage(input); });
        run("map restoration", [&] { map_stage(input, map); });
        run("missing plating map", [&] { missing_map(input, temporary.root); });
        run("partial/repeated restoration", [&] { partial_map(xml, temporary.root, map); });
        for (const std::string scenario :
             {"file-only", "all-pending", "no-holes", "same-layer", "no-dielectric"})
            run(scenario, [&] { round_boundaries(xml, temporary.root, map, scenario); });
        run("file-plated mixed slot layers", [&] { mixed_slots(temporary.root, true); });
        run("map-restored mixed slot layers", [&] { mixed_slots(temporary.root, false); });
        run("slot error propagation", [&] { slot_error(temporary.root); });
        run("mask index remapping", [&] { mask_indices(xml, temporary.root); });
        run("alternating export/public/stream reads", [&] { alternating(input, xml); });
        run("mapping rejection parity", [&] { mapping_errors(input, temporary.root); });
        std::cout << executed << " scenarios executed, " << failures << " failed\n";
        return failures ? 1 : 0;
    } catch (const std::exception& error) {
        std::cerr << "test setup: " << error.what() << '\n';
        return 1;
    }
}
