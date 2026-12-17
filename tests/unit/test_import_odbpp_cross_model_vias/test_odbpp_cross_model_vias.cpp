#include "chipcae/geometry/ecad/odbpp.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <numbers>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace chipcae::geometry::ecad;
using Clock = std::chrono::steady_clock;
using std::numbers::pi;

const fs::path source = CHIPCAE_TEST_SOURCE_DIR;
const fs::path data = source / "tests/integration/ecad/data/odbpp";
const std::string materials =
    R"("copper":"cu","Copper":"cu","COPPER":"cu","FR4":"fr4_eq","fr4":"fr4_eq","layer:DIELECTRIC_1":"fr4_eq","copper_base":"fr4_eq")";
const std::string reference = "map:synthetic 25um per test_odbpp_map.cpp:506";
const std::vector<std::size_t> dielectrics{1, 3, 5};
constexpr double circle_area = pi * (.5 * .5 - .475 * .475);
constexpr double slot_area = circle_area + 2 * 1 * (.5 - .475);

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

// Keep the independent IPC control and boundary cases visible even when ODB drops both holes.
struct Suite {
    int passed = 0, failed = 0;
    void run(const std::string& name, auto test) {
        try {
            test();
            ++passed;
        } catch (const std::exception& e) {
            ++failed;
            std::cerr << "FAIL " << name << " - " << e.what() << '\n';
        }
    }
};

struct Temporary {
    fs::path root;
    Temporary() {
        std::random_device random;
        do {
            root = fs::temp_directory_path() / ("odbpp-vias-" + std::to_string(random()));
        } while (!fs::create_directory(root));
    }
    ~Temporary() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path);
    out << text;
    out.close();
    require(out.good(), "cannot write " + path.string());
}

std::string read(const fs::path& path) {
    std::ifstream in(path);
    require(in.good(), "cannot read " + path.string());
    return {std::istreambuf_iterator<char>(in), {}};
}

bool reported(const EcadModel& model, std::string_view prefix) {
    return std::any_of(
        model.report.unsupported.begin(), model.report.unsupported.end(), [&](const auto& entry) {
            return entry.code == "IMPORT_UNSUPPORTED_ELEMENT" && entry.element.starts_with(prefix);
        });
}

void counts(const EcadModel& m, std::size_t built, std::size_t pending) {
    require(m.vias.size() == built && m.vias_missing_plating.size() == pending,
            "expected vias=" + std::to_string(built) + " pending=" + std::to_string(pending) +
                ", got vias=" + std::to_string(m.vias.size()) +
                " pending=" + std::to_string(m.vias_missing_plating.size()));
    if (built == 0)
        require(m.via_fractions.empty(), "empty model has via fractions");
}

double diameter(const PendingVia& hole) {
    return hole.diameter_dbu;
}
double diameter(const Via& hole) {
    return 2 * hole.outer_radius_dbu;
}

void describe(const EcadModel& m, const std::string& label, Clock::time_point start) {
    const auto ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    std::cout << label << " ms=" << ms << " dbu_m=" << m.dbu_m << " vias=" << m.vias.size()
              << " pending=" << m.vias_missing_plating.size() << '\n';
    for (const auto& item : m.report.unsupported)
        if (item.element.starts_with("Slot:") || item.element.starts_with("ViaPlatingMissing:"))
            std::cout << "  " << item.element << '\n';
    const double mm = m.dbu_m * 1000;
    auto site = [&](const auto& h) {
        std::cout << "  id=" << h.id << " index=" << h.parse_index << " center_mm=("
                  << h.position[0] * mm << ',' << h.position[1] * mm
                  << ") diameter_mm=" << diameter(h) * mm
                  << " straight_mm=" << h.slot_length_dbu * mm << " angle_rad=" << h.slot_angle_rad
                  << " span=" << h.start_layer << "->" << h.end_layer;
    };
    for (const auto& h : m.vias_missing_plating) {
        site(h);
        std::cout << " pending\n";
    }
    for (const auto& v : m.vias) {
        site(v);
        std::cout << " source=" << v.plating_source << " reference=" << v.plating_reference
                  << " wall_um=" << v.plating_thickness_m * 1e6 << " dielectric";
        for (auto layer : v.dielectric_layers)
            std::cout << ' ' << layer;
        std::cout << '\n';
    }
    for (const auto& c : m.via_fractions) {
        const double area = (c.upper[0] - c.lower[0]) * (c.upper[1] - c.lower[1]) * mm * mm;
        std::cout << "  layer=" << c.layer << " via_count=" << c.via_count
                  << " fraction=" << c.fraction << " wall_mm2=" << area * c.fraction << '\n';
    }
}

EcadModel import_board(const fs::path& input, bool odb) {
    const auto start = Clock::now();
    auto result = odb ? read_odbpp(input) : read_ipc2581(input);
    require(bool(result), input.string() + " " + result.error);
    describe(result.model, input.filename().string() + " import", start);
    return std::move(result.model);
}

void apply_map(EcadModel& m, const fs::path& map, const std::string& label = {}) {
    std::string error;
    const auto start = Clock::now();
    const bool ok = apply_material_map(m, map, &error);
    if (!label.empty())
        describe(m, label, start);
    require(ok, error);
}

// Shape and plating lengths are checked in metres, angles in radians.
bool near(double actual, double expected) {
    return std::isfinite(actual) && std::isfinite(expected) &&
           std::abs(actual - expected) <= 1e-14 + 1e-12 * std::abs(expected);
}

void shape(const EcadModel& m,
           const auto& h,
           double x_mm,
           double y_mm,
           double width_mm,
           double straight_mm,
           double angle_deg) {
    require(!h.id.empty(), "empty hole ID");
    require(std::abs(h.position[0] * m.dbu_m - x_mm * .001) <= m.dbu_m &&
                std::abs(h.position[1] * m.dbu_m - y_mm * .001) <= m.dbu_m,
            "wrong center or source order for " + h.id);
    require(near(diameter(h) * m.dbu_m, width_mm * .001) &&
                near(h.slot_length_dbu * m.dbu_m, straight_mm * .001),
            "wrong short diameter or straight length for " + h.id);
    if (straight_mm > 0)
        require(std::abs(std::remainder(h.slot_angle_rad - angle_deg * pi / 180, pi)) <= 1e-12,
                "wrong major axis for " + h.id);
}

void mapped_wall(const Via& via) {
    require(via.plating_source == "map" && via.plating_reference == reference &&
                near(via.plating_thickness_m, 25e-6),
            "wrong map plating or reference for " + via.id);
}

void fractions(const EcadModel& m,
               const std::vector<std::size_t>& layers,
               std::size_t count,
               double expected_mm2) {
    require(m.via_fractions.size() == layers.size(), "wrong number of automatic cells");
    for (const auto layer : layers) {
        const auto it = std::find_if(m.via_fractions.begin(),
                                     m.via_fractions.end(),
                                     [&](const auto& cell) { return cell.layer == layer; });
        require(it != m.via_fractions.end() && it->via_count == count &&
                    std::isfinite(it->fraction) && it->fraction >= 0 && it->fraction <= 1,
                "invalid cell on dielectric " + std::to_string(layer));
        const double width = (it->upper[0] - it->lower[0]) * m.dbu_m * 1000;
        const double height = (it->upper[1] - it->lower[1]) * m.dbu_m * 1000;
        const double area = width * height * it->fraction;
        require(width > 0 && height > 0 && std::abs(area - expected_mm2) <= 1e-4 * expected_mm2,
                "wall area on dielectric " + std::to_string(layer) + " expected " +
                    std::to_string(expected_mm2) + " mm^2, got " + std::to_string(area));
    }
}

void same_site(const auto& a, const auto& b) {
    require(a.id == b.id && a.parse_index == b.parse_index && a.position == b.position &&
                a.start_layer == b.start_layer && a.end_layer == b.end_layer &&
                near(diameter(a), diameter(b)) && near(a.slot_length_dbu, b.slot_length_dbu) &&
                near(a.slot_angle_rad, b.slot_angle_rad),
            "hole identity, order, span or geometry changed for " + a.id);
}

void same_holes(const EcadModel& a, const EcadModel& b) {
    counts(b, a.vias.size(), a.vias_missing_plating.size());
    require(near(a.dbu_m, b.dbu_m), "different DBU");
    for (std::size_t i = 0; i < a.vias_missing_plating.size(); ++i)
        same_site(a.vias_missing_plating[i], b.vias_missing_plating[i]);
    for (std::size_t i = 0; i < a.vias.size(); ++i) {
        const auto& x = a.vias[i];
        const auto& y = b.vias[i];
        same_site(x, y);
        require(x.dielectric_layers == y.dielectric_layers &&
                    x.plating_source == y.plating_source &&
                    x.plating_reference == y.plating_reference &&
                    near(x.plating_thickness_m, y.plating_thickness_m) &&
                    near(x.inner_radius_dbu, y.inner_radius_dbu),
                "plating or crossed layers changed for " + x.id);
    }
    require(a.via_fractions.size() == b.via_fractions.size(), "cell count changed");
    for (std::size_t i = 0; i < a.via_fractions.size(); ++i) {
        const auto& x = a.via_fractions[i];
        const auto& y = b.via_fractions[i];
        require(x.layer == y.layer && x.via_count == y.via_count && near(x.fraction, y.fraction),
                "cell layer, count or fraction changed");
        for (std::size_t axis = 0; axis < 2; ++axis)
            require(near(x.lower[axis], y.lower[axis]) && near(x.upper[axis], y.upper[axis]),
                    "cell bounds changed");
    }
}

// These holes have distinct x coordinates. Pair in physical space, independently of
// both the exporter IDs and the order used to verify source preservation below.
void pair_centers(const EcadModel& odb, const EcadModel& ipc, bool plated) {
    auto centers = [&](const EcadModel& m) {
        std::vector<std::array<double, 2>> points;
        auto add = [&](const auto& h) {
            points.push_back({h.position[0] * m.dbu_m, h.position[1] * m.dbu_m});
        };
        if (plated)
            std::for_each(m.vias.begin(), m.vias.end(), add);
        else
            std::for_each(m.vias_missing_plating.begin(), m.vias_missing_plating.end(), add);
        std::sort(points.begin(), points.end());
        return points;
    };
    const auto a = centers(odb), b = centers(ipc);
    require(a.size() == 2 && b.size() == 2, "need both holes in each format to pair centers");
    for (std::size_t i = 0; i < a.size(); ++i)
        for (std::size_t axis = 0; axis < 2; ++axis)
            require(std::abs(a[i][axis] - b[i][axis]) <= std::max(odb.dbu_m, ipc.dbu_m),
                    "cross-model center differs by more than one DBU");
}

void check_stack(const EcadModel& odb, const EcadModel& ipc) {
    require(odb.layers.size() == 7 && ipc.layers.size() == 7, "expected seven retained layers");
    for (std::size_t i = 0; i < odb.layers.size(); ++i) {
        const auto& a = odb.layers[i];
        const auto& b = ipc.layers[i];
        require(a.copper == (i % 2 == 0) && a.copper == b.copper && a.material == b.material,
                "cross-model copper/material mismatch on " + a.name);
        require(std::abs(a.thickness_m - b.thickness_m) <=
                    1e-6 * std::max(std::abs(a.thickness_m), std::abs(b.thickness_m)),
                "cross-model thickness mismatch on " + a.name);
        if (a.copper) {
            std::cout << "  copper " << a.name << '/' << b.name
                      << " ODB/IPC um=" << a.thickness_m * 1e6 << '/' << b.thickness_m * 1e6
                      << '\n';
            require(near(a.thickness_m, 35e-6) && near(b.thickness_m, 35e-6),
                    "expected 35 um copper on " + a.name);
        }
    }
}

void check_board(const EcadModel& m, bool odb, bool slot_first, bool plated) {
    counts(m, plated ? 2 : 0, plated ? 0 : 2);
    require(reported(m, "ViaPlatingMissing:") == !plated, "wrong missing-plating diagnostic");
    if (odb)
        require(reported(m, "Slot:"), "lost ODB slot diagnostic");
    const auto sites = [&](const auto& holes) {
        require(holes[0].parse_index < holes[1].parse_index && holes[0].id != holes[1].id,
                "holes need distinct IDs and increasing source indices");
        shape(m, holes[slot_first ? 1 : 0], 17, -22, 1, 0, 0);
        shape(m, holes[slot_first ? 0 : 1], 23, -22, 1, 1, 90);
        for (const auto& h : holes)
            require(h.start_layer == (odb ? "F.CU" : "F.Cu") &&
                        h.end_layer == (odb ? "B.CU" : "B.Cu"),
                    "wrong directed top-to-bottom span for " + h.id);
    };
    if (!plated) {
        sites(m.vias_missing_plating);
        return;
    }
    sites(m.vias);
    for (const auto& v : m.vias) {
        mapped_wall(v);
        require(v.dielectric_layers == dielectrics && near(v.inner_radius_dbu * m.dbu_m, .000475),
                "wrong dielectric span or inner radius for " + v.id);
    }
    fractions(m, dielectrics, 2, circle_area + slot_area);
}

void same_board(const EcadModel& expected, const EcadModel& actual) {
    same_holes(expected, actual);
    require(expected.layers.size() == actual.layers.size(), "different stack sizes");
    for (std::size_t i = 0; i < expected.layers.size(); ++i) {
        const auto& a = expected.layers[i];
        const auto& b = actual.layers[i];
        require(a.name == b.name && a.material == b.material && a.metal == b.metal &&
                    a.copper == b.copper && near(a.thickness_m, b.thickness_m),
                "stack mismatch on " + a.name);
    }
}

using Boards = std::array<EcadModel, 3>;
const std::array<std::string, 3> formats{"ODB directory", "ODB archive", "IPC"};

void board_cases(Suite& suite, const Boards& raw, const fs::path& root) {
    const auto check = [&](const Boards& boards, const std::string& stage, bool plated) {
        for (std::size_t i = 0; i < boards.size(); ++i) {
            suite.run(formats[i] + " " + stage, [&] {
                const auto& m = boards[i];
                check_board(m, i != 2, i != 2, plated);
                if (plated) {
                    counts(raw[i], 0, 2);
                    for (std::size_t j = 0; j < 2; ++j)
                        same_site(raw[i].vias_missing_plating[j], m.vias[j]);
                }
            });
        }
        suite.run(stage + " directory/archive", [&] { same_board(boards[0], boards[1]); });
        suite.run(stage + " cross-model centers",
                  [&] { pair_centers(boards[1], boards[2], plated); });
    };
    check(raw, "initial", false);
    for (bool plated : {false, true}) {
        const std::string stage = plated ? "positive" : "seven-key";
        const auto map = root / (plated ? "positive.json" : "seven.json");
        auto boards = raw;
        for (std::size_t i = 0; i < boards.size(); ++i) {
            apply_map(boards[i], map, formats[i] + " " + stage);
            if (!plated)
                suite.run(formats[i] + " unchanged without plating",
                          [&] { same_holes(raw[i], boards[i]); });
        }
        suite.run(stage + " cross-model stack", [&] { check_stack(boards[1], boards[2]); });
        check(boards, stage, plated);
        if (plated) {
            // A second pass sees fr4_eq on both dielectrics and copper bases.
            // Add only the two missing layer lookups for this independent repeat
            // test. A global fr4_eq key would also change the copper metal ID.
            auto repeat = read(map);
            repeat.insert(1, R"("layer:DIELECTRIC_2":"fr4_eq","layer:DIELECTRIC_3":"fr4_eq",)");
            write(root / "repeat.json", repeat);
            for (std::size_t i = 0; i < boards.size(); ++i)
                suite.run(formats[i] + " repeat", [&] {
                    auto repeated = raw[i];
                    apply_map(repeated, root / "repeat.json");
                    same_board(boards[i], repeated);
                    apply_map(repeated, root / "repeat.json", formats[i] + " repeat");
                    same_board(boards[i], repeated);
                    counts(repeated, 2, 0);
                });
        }
    }
}

void reversed_inputs(Suite& suite, const fs::path& root) {
    const auto directory = root / "reversed";
    fs::copy(data / "kicad4l", directory, fs::copy_options::recursive);
    const auto features = directory / "steps/pcb/layers/drill_plated_f.cu-b.cu/features";
    auto pads = read(features);
    const auto slot = pads.find("P 23.0 -22.0 ");
    const auto circle = pads.find("P 17.0 -22.0 ");
    require(slot < circle && circle != std::string::npos, "missing ODB drill records");
    const auto end = pads.find('\n', circle);
    require(end != std::string::npos, "missing end of ODB drill line");
    std::rotate(pads.begin() + slot, pads.begin() + circle, pads.begin() + end + 1);
    write(features, pads);

    auto xml = read(data / "kicad4l.ipc2581.xml");
    const auto hole_block = xml.find(R"(<LayerFeature layerRef="F.Cu_B.Cu">)");
    const auto slot_block = xml.find(R"(<LayerFeature layerRef="F.Cu_B.Cu_1">)");
    const auto after = xml.find("</Step>", slot_block);
    require(hole_block < slot_block && slot_block < after && after != std::string::npos,
            "missing IPC drill blocks");
    std::rotate(xml.begin() + hole_block, xml.begin() + slot_block, xml.begin() + after);
    write(root / "reversed.xml", xml);
    auto odb = import_board(directory, true);
    auto ipc = import_board(root / "reversed.xml", false);
    for (bool plated : {false, true}) {
        const std::string stage = plated ? "reversed positive" : "reversed initial";
        if (plated) {
            apply_map(odb, root / "positive.json", "ODB " + stage);
            apply_map(ipc, root / "positive.json", "IPC " + stage);
        }
        suite.run("ODB " + stage, [&] { check_board(odb, true, false, plated); });
        suite.run("IPC " + stage, [&] { check_board(ipc, false, true, plated); });
        suite.run(stage + " centers", [&] { pair_centers(odb, ipc, plated); });
    }
}

fs::path variant(const fs::path& root,
                 const std::string& key,
                 const std::string& value,
                 bool with_source = true) {
    const auto path = root / "variant.json";
    const std::string provenance =
        R"(,"via_plating_thickness_source":"synthetic 25um per test_odbpp_map.cpp:506")";
    write(path,
          "{" + materials + ",\"via_plating_thickness_m" + key + "\":" + value +
              (with_source ? provenance : "") + "}");
    return path;
}

void map_cases(Suite& suite, const Boards& raw, const fs::path& root) {
    // Like the three-layer ODB job, this control can use the exact positive map
    // twice because the map already contains a layer key for DIELECTRIC_1.
    suite.run("IPC repeated positive map", [&] {
        const auto path = root / "one-dielectric.xml";
        write(path, R"XML(<IPC-2581><Ecad><CadHeader units="MILLIMETER"/><CadData>
<Layer name="Top" layerFunction="CONDUCTOR"/>
<Layer name="DIELECTRIC_1" layerFunction="DIELPREG"/>
<Layer name="Bottom" layerFunction="CONDUCTOR"/>
<Layer name="Route" layerFunction="ROUT"><Span fromLayer="Top" toLayer="Bottom"/></Layer>
<Stackup><StackupGroup name="board">
<StackupLayer layerOrGroupRef="Top" thickness="0.035"/>
<StackupLayer layerOrGroupRef="DIELECTRIC_1" thickness="0.2"/>
<StackupLayer layerOrGroupRef="Bottom" thickness="0.035"/>
</StackupGroup></Stackup>
<Step name="pcb"><Profile><Polygon><PolyBegin x="0" y="0"/>
<PolyStepSegment x="20" y="0"/><PolyStepSegment x="20" y="10"/>
<PolyStepSegment x="0" y="10"/></Polygon></Profile>
<LayerFeature layerRef="Route"><Set>
<Hole name="H" diameter="1" x="5" y="5" platingStatus="PLATED"/>
<SlotCavity name="S" platingStatus="PLATED"><Location x="10" y="5"/>
<Oval width="1" height="2"/></SlotCavity>
</Set></LayerFeature></Step></CadData></Ecad></IPC-2581>)XML");
        auto m = import_board(path, false);
        counts(m, 0, 2);
        apply_map(m, root / "positive.json");
        counts(m, 2, 0);
        fractions(m, {1}, 2, circle_area + slot_area);
        const auto once = m;
        apply_map(m, root / "positive.json", "IPC repeated exact positive map");
        same_board(once, m);
    });
    for (std::size_t i : {0u, 2u}) {
        const auto& name = formats[i];
        const std::string pair = i == 0 ? "@F.CU|B.CU#" : "@F.Cu|B.Cu#";
        const auto reject =
            [&](const std::string& title, const fs::path& path, const std::string& reason) {
                suite.run(name + " " + title, [&] {
                    auto m = raw[i];
                    std::string error;
                    const bool ok = apply_material_map(m, path, &error);
                    require(!ok && error.find(reason) != std::string::npos,
                            "expected rejection " + reason + ", got " + (ok ? "success" : error));
                    same_holes(raw[i], m);
                });
            };
        reject("missing source",
               variant(root, "", "0.000025", false),
               "missing via_plating_thickness_source");
        for (const std::string value : {"0", "-0.000025", "1e999", "NaN"})
            reject(
                "invalid wall " + value, variant(root, "", value), "invalid via plating thickness");
        reject(
            "excessive wall", variant(root, "", "0.00051"), "via plating thickness >= hole radius");
        reject("unmatched diameter",
               variant(root, pair + "0.0008", "0.000025"),
               "via diameter key matches no hole");
        suite.run(name + " circle only", [&] {
            auto m = raw[i];
            apply_map(m, variant(root, pair + "0.001", "0.000025"), name + " diameter map");
            counts(m, 1, 1);
            const auto& via = m.vias.front();
            const auto& slot = m.vias_missing_plating.front();
            shape(m, via, 17, -22, 1, 0, 0);
            shape(m, slot, 23, -22, 1, 1, 90);
            mapped_wall(via);
            require(via.dielectric_layers == dielectrics && reported(m, "ViaPlatingMissing:"),
                    "partial mapping lost span or missing-plating diagnostic");
            counts(raw[i], 0, 2);
            same_site(raw[i].vias_missing_plating[i == 0 ? 1 : 0], via);
            same_site(raw[i].vias_missing_plating[i == 0 ? 0 : 1], slot);
            fractions(m, dielectrics, 1, circle_area);
        });
    }
}

std::string tool(const std::string& type, const std::string& size = "1", int num = 1) {
    return "TOOLS {\nNUM=" + std::to_string(num) + "\nTYPE=" + type + "\nFINISH_SIZE=" + size +
           "\n}\n";
}

const std::string circle = "$0 r1000\nP 5 5 0 P 0 0\n";
const std::string slot = "$1 oval1000x2000\nP 10 5 1 P 0 0\n";
struct Drill {
    std::string features = circle + slot;
    std::string tools = tool("PLATED");
    std::string attributes{};
    std::string span = "START_NAME=tOp\nEND_NAME=bOttOm\n";
};

// A unique job per read keeps absent tools and layer attributes genuinely absent.
ImportResult synthetic(const std::vector<Drill>& drills,
                       const std::string& units = "MM",
                       bool duplicate_top = false) {
    Temporary job;
    const auto pcb = job.root / "steps/pcb";
    const auto layers = pcb / "layers";
    const std::string header = "UNITS=" + units + "\n";
    std::string matrix = header + "STEP {\nNAME=pcb\n}\n"
                                  "LAYER {\nROW=1\nNAME=Top\nTYPE=SIGNAL\n}\n"
                                  "LAYER {\nROW=2\nNAME=DIELECTRIC_1\nTYPE=DIELECTRIC\n}\n"
                                  "LAYER {\nROW=3\nNAME=Bottom\nTYPE=SIGNAL\n}\n";
    if (duplicate_top)
        matrix += "LAYER {\nROW=4\nNAME=TOP\nTYPE=SIGNAL\n}\n";
    write(pcb / "profile",
          header + "S P 0\nOB 0 0 I\nOS 40 0\nOS 40 40\nOS 0 40\nOS 0 0\nOE\nSE\n");
    // Only a drill layer may supply file plating.
    write(job.root / "misc/attrlist", ".plating_thickness=0.2\n");
    write(layers / "top/attrlist", ".layer_dielectric=0.035\n.plating_thickness=0.1\n");
    write(layers / "bottom/attrlist", ".layer_dielectric=0.035\n");
    write(layers / "dielectric_1/attrlist", ".layer_dielectric=0.2\n.material=fr4\n");
    for (std::size_t i = 0; i < drills.size(); ++i) {
        const auto name = "D" + std::to_string(i);
        const auto& d = drills[i];
        matrix += "LAYER {\nROW=" + std::to_string(i + 5) + "\nNAME=" + name + "\nTYPE=DRILL\n" +
                  d.span + "}\n";
        write(layers / name / "features",
              d.features.starts_with("UNITS=") ? d.features : header + d.features);
        if (!d.tools.empty())
            write(layers / name / "tools",
                  d.tools.starts_with("UNITS=") ? d.tools : header + d.tools);
        if (!d.attributes.empty())
            write(layers / name / "attrlist", d.attributes);
    }
    write(job.root / "matrix/matrix", matrix);
    return read_odbpp(job.root);
}

void unsupported_cases(Suite& suite, const fs::path& positive) {
    const auto exclude = [&](const std::string& name,
                             const Drill& d,
                             std::string_view diagnostic,
                             bool duplicate = false) {
        suite.run(name, [&] {
            auto result = synthetic({d}, "MM", duplicate);
            require(bool(result), result.error);
            auto& m = result.model;
            counts(m, 0, 0);
            if (!diagnostic.empty())
                require(reported(m, diagnostic), "lost " + std::string(diagnostic));
            apply_map(m, positive);
            counts(m, 0, 0);
            if (!diagnostic.empty() && diagnostic != "ViaPlatingMissing:")
                require(reported(m, diagnostic), "mapping removed " + std::string(diagnostic));
        });
    };
    for (const std::string type : {"NON-PLATED", "SLOT", "UNKNOWN"}) {
        exclude(
            type, {circle + slot, tool(type)}, type == "UNKNOWN" ? "ViaToolUnsupported:" : "Slot:");
        const auto other = tool(type, "1", 2);
        exclude(
            "plated then " + type, {circle + slot, tool("PLATED") + other}, "ViaToolAmbiguous:");
        exclude(
            type + " then plated", {circle + slot, other + tool("PLATED")}, "ViaToolAmbiguous:");
    }
    exclude("missing tools", {circle + slot, ""}, "ViaPlatingMissing:");
    exclude("tool matches only long dimension",
            {"$0 oval2000x1000\nP 5 5 0 P 0 0\n", tool("PLATED", "2")},
            "Slot:");
    for (const std::string size : {"1.00051", "0", "-1"})
        exclude("unmatched tool " + size, {circle + slot, tool("VIA", size)}, "ViaPlatingMissing:");
    exclude("negative pads", {"$0 r1000\n$1 oval1000x2000\nP 5 5 0 N 0 0\nP 10 5 1 N 0 0\n"}, "");
    exclude("rectangle", {"$0 rect1000x2000\nP 5 5 0 P 0 0\n"}, "Slot:");
    exclude("unknown symbol", {"$0 custom\nP 5 5 0 P 0 0\n"}, "Symbol:");
    exclude("routed line", {"$0 r1000\nL 1 2 3 4 0 P 0\n"}, "Slot:");
    exclude("routed arc", {"$0 r1000\nA 1 0 0 1 0 0 0 P 0 N\n"}, "Slot:");
    exclude("missing end", {.span = "START_NAME=Top\n"}, "ViaSpan:");
    exclude("missing start", {.span = "START_NAME=Absent\nEND_NAME=Bottom\n"}, "ViaSpan:");
    exclude("non-copper end", {.span = "START_NAME=Top\nEND_NAME=DIELECTRIC_1\n"}, "ViaSpan:");
    exclude("folded duplicate", {}, "ViaSpan:", true);
    exclude("identical endpoints", {.span = "START_NAME=Top\nEND_NAME=TOP\n"}, "Slot:");
    exclude("unknown orientation",
            {circle + "$1 oval1000x2000\nP 10 5 1 P 0 12\n"},
            "steps/pcb/layers/D0/features: unknown pad orientation");
    exclude("feature units",
            {"UNITS=INCH\n" + circle + slot},
            "steps/pcb/layers/D0/features: unit mismatch");
    exclude("tool units",
            {circle + slot, "UNITS=INCH\n" + tool("PLATED")},
            "steps/pcb/layers/D0/tools: unit mismatch");
    exclude("invalid file annulus", {.attributes = ".plating_thickness=0.51\n"}, "ViaGeometry:");
    exclude(
        "collapsed file annulus", {.attributes = ".plating_thickness=1e-300\n"}, "ViaGeometry:");
    for (const std::string value : {"0", "-0.1", "nan", "0.025junk"})
        exclude("invalid drill plating " + value,
                {.attributes = ".plating_thickness=" + value + "\n"},
                "ViaPlatingMissing:");
}

void malformed_cases(Suite& suite, const fs::path& positive) {
    const auto invalid = [&](const std::string& name, const Drill& d) {
        suite.run(name, [&] {
            auto result = synthetic({d});
            if (!result) {
                require(result.error.starts_with("IMPORT_REJECTED:"), result.error);
                return;
            }
            auto& m = result.model;
            counts(m, 0, 0);
            require(!m.report.unsupported.empty(), "bad drill input silently discarded");
            apply_map(m, positive);
            counts(m, 0, 0);
        });
    };
    for (const std::string symbol : {"r0",
                                     "r1000x2000",
                                     "oval1000",
                                     "oval0x1000",
                                     "oval1000x-1",
                                     "oval1000xnan",
                                     "oval1000xinf",
                                     "oval1000x1e100",
                                     "oval1000x2000junk"})
        invalid(symbol, {"$0 " + symbol + "\nP 5 5 0 P 0 0\n"});
    for (const std::string value : {"NaN", "inf", "1e999"}) {
        invalid("coordinate " + value, {"$0 r1000\nP 5 " + value + " 0 P 0 0\n"});
        invalid("angle " + value, {"$0 oval1000x2000\nP 5 5 0 P 0 8 " + value + "\n"});
        invalid("tool " + value, {slot, tool("PLATED", value)});
    }
    invalid("DBU overflow", {"$0 r1000\nP 1e30 5 0 P 0 0\n"});
    // Both values fit int64 on the model grid, but exceed the via ring grid's range.
    invalid("slot length overflow", {"$0 oval1000x1e16\nP 5 5 0 P 0 0\n"});
    invalid("slot center overflow", {"$0 oval1000x2000\nP 1e15 5 0 P 0 0\n"});
    invalid("circle raster overflow", {"$0 r1000\nP 1e9 5 0 P 0 0\n"});
    suite.run("bad candidates leave valid hits on the same layers usable", [&] {
        const Drill pending{
            "$0 r1000x2000\nP 3 5 0 P 0 0\n$1 r1000\nP 1e9 5 1 P 0 0\nP 5 5 1 P 0 0\n"};
        const Drill file{"$0 oval1000x2000\nP 1e15 5 0 P 0 0\nP 10 5 0 P 0 0\n",
                         tool("PLATED"),
                         ".plating_thickness=0.02\n"};
        auto result = synthetic({pending, file});
        require(bool(result), result.error);
        auto& m = result.model;
        counts(m, 1, 1);
        require(reported(m, "Symbol:D0:0") && reported(m, "ViaGeometry:D0") &&
                    reported(m, "ViaGeometry:D1") && reported(m, "Slot:D1"),
                "expected layer-specific diagnostics for discarded candidates");
        shape(m, m.vias_missing_plating.front(), 5, 5, 1, 0, 0);
        shape(m, m.vias.front(), 10, 5, 1, 1, 90);
        apply_map(m, positive);
        counts(m, 2, 0);
        mapped_wall(m.vias.front());
        require(m.vias.back().plating_source == "file", "lost file slot");
    });
}

void transform_cases(Suite& suite, const fs::path& positive) {
    suite.run("rounding on the short diameter", [&] {
        auto result = synthetic({{circle + slot, tool("VIA", "1.00049")}});
        require(bool(result), result.error);
        auto& m = result.model;
        counts(m, 0, 2);
        shape(m, m.vias_missing_plating[0], 5, 5, 1, 0, 0);
        shape(m, m.vias_missing_plating[1], 10, 5, 1, 1, 90);
        apply_map(m, positive);
        counts(m, 2, 0);
        fractions(m, {1}, 2, circle_area + slot_area);
        const auto once = m;
        apply_map(m, positive);
        same_holes(once, m);
    });
    struct Transform {
        std::string symbol, orientation;
        double degrees;
    };
    for (const Transform& t : std::vector<Transform>{{"oval2000x1000", "1", 90},
                                                     {"oval1000x2000", "3", 0},
                                                     {"oval2000x1000", "8 32.5", 32.5},
                                                     {"oval1000x2000", "9 30", 120},
                                                     {"oval2000x1000", "9 -30", 150},
                                                     {"oval2000x1000", "8 750", 30}}) {
        suite.run(t.symbol + " orientation " + t.orientation, [&] {
            const std::string pad = "$0 " + t.symbol + "\nP 8 3 0 P 0 " + t.orientation + "\n";
            // Both finish sizes round to the short dimension on the micrometre grid.
            const auto tools = tool("VIA", "1.00049") + tool("plated", "1", 2);
            auto result = synthetic({{pad, tools, "", "START_NAME=bottom\nEND_NAME=TOP\n"}});
            require(bool(result), result.error);
            auto& m = result.model;
            counts(m, 0, 1);
            require(reported(m, "Slot:") && reported(m, "ViaPlatingMissing:"),
                    "slot-only layer needs both diagnostics");
            const auto pending = m.vias_missing_plating.front();
            shape(m, pending, 8, 3, 1, 1, t.degrees);
            require(pending.start_layer == "Bottom" && pending.end_layer == "Top",
                    "case-insensitive lookup lost the directed matrix names");
            apply_map(m, positive);
            counts(m, 1, 0);
            same_site(pending, m.vias.front());
            mapped_wall(m.vias.front());
            fractions(m, {1}, 1, slot_area);
        });
    }
    suite.run("inch drill and mil apertures", [&] {
        const std::string pads = "$0 r40\n$1 oval80x40\nP 0.25 0.5 0 P 0 0\nP 0.5 0.5 1 P 0 5\n";
        auto result = synthetic({{pads, tool("VIA", "0.04")}}, "INCH");
        require(bool(result), result.error);
        auto& m = result.model;
        counts(m, 0, 2);
        shape(m, m.vias_missing_plating[0], 6.35, 12.7, 1.016, 0, 0);
        shape(m, m.vias_missing_plating[1], 12.7, 12.7, 1.016, 1.016, 90);
        const auto pending = m.vias_missing_plating;
        apply_map(m, positive);
        counts(m, 2, 0);
        for (std::size_t i = 0; i < 2; ++i) {
            same_site(pending[i], m.vias[i]);
            mapped_wall(m.vias[i]);
        }
    });
}

void file_wall(const Via& v, double dbu) {
    require(v.plating_source == "file" &&
                v.plating_reference.find(".plating_thickness") != std::string::npos &&
                near(v.plating_thickness_m, 20e-6) && near(v.inner_radius_dbu * dbu, .00048),
            "expected 20 um drill-attribute plating for " + v.id);
}

void mixed_cases(Suite& suite, const fs::path& root) {
    constexpr double file_circle = pi * (.5 * .5 - .48 * .48);
    constexpr double file_pair = 2 * file_circle + 2 * 1 * (.5 - .48);
    const Drill plated{slot + circle, tool("PLATED"), ".plating_thickness=0.020\n"};
    const auto mapped_circle =
        [&](const std::string& name, const std::string& pad, std::int64_t x) {
            suite.run(name, [&] {
                auto result = synthetic({{pad, tool("PLATED"), ".plating_thickness=0.02\n"}});
                require(bool(result), result.error);
                auto& m = result.model;
                counts(m, 1, 0);
                const auto& via = m.vias.front();
                require(via.id == "D0:0" && via.start_layer == "Top" && via.end_layer == "Bottom" &&
                            via.dielectric_layers == std::vector<std::size_t>{1},
                        "mapper circle identity or span changed");
                require(m.report.unsupported.empty(), "additional diagnostic for a mapped circle");
                require(via.position[0] == x && via.position[1] == 5000 &&
                            near(via.outer_radius_dbu, 500) && near(via.slot_length_dbu, 0),
                        "mapper circle geometry changed");
                file_wall(via, m.dbu_m);
                fractions(m, {1}, 1, file_circle);
                const auto before = m;
                apply_map(m, root / "positive.json");
                same_holes(before, m);
            });
        };
    mapped_circle("mapper uses the first dimension of a file-plated round aperture",
                  "$0 r1000x2000\nP 5 5 0 P 0 0\n",
                  5000);
    // The outer edge is exactly 2^34 DBU, accepted by the mapper's circle rasterizer.
    mapped_circle("file circle at the raster boundary",
                  "$0 r1000\nP 17179868.684 5 0 P 0 0\n",
                  17'179'868'684);
    suite.run("skipped coincident pads cannot claim a later file circle", [&] {
        const Drill skipped{circle, tool("NON-PLATED"), ".plating_thickness=0.03\n"};
        const Drill hits{"$2 r2000\nP 5 5 2 P 0 0\n" + slot + circle,
                         plated.tools + tool("NON-PLATED", "2", 2),
                         plated.attributes};
        auto result = synthetic({skipped, hits});
        require(bool(result), result.error);
        const auto& m = result.model;
        counts(m, 2, 0);
        shape(m, m.vias[0], 10, 5, 1, 1, 90);
        shape(m, m.vias[1], 5, 5, 1, 0, 0);
        require(m.vias[1].id == "D1:0" &&
                    m.vias[1].plating_reference == "file:D1:.plating_thickness" &&
                    m.vias[0].parse_index < m.vias[1].parse_index,
                "wrong file layer or order");
        file_wall(m.vias[1], m.dbu_m);
    });
    suite.run("unreliable input only suppresses recovery on the affected layer", [&] {
        const Drill mismatch{circle + slot, "UNITS=INCH\n" + tool("PLATED")};
        const Drill unlinked{circle + slot, "", plated.attributes};
        auto result = synthetic({mismatch, unlinked, {slot}});
        require(bool(result), result.error);
        auto& m = result.model;
        counts(m, 1, 1);
        require(m.vias.front().id == "D1:0" &&
                    m.vias.front().parse_index < m.vias_missing_plating.front().parse_index,
                "lost the mapper's file circle or source order");
        file_wall(m.vias.front(), m.dbu_m);
        shape(m, m.vias_missing_plating.front(), 10, 5, 1, 1, 90);
        apply_map(m, root / "positive.json");
        counts(m, 2, 0);
        file_wall(m.vias.front(), m.dbu_m);
        mapped_wall(m.vias.back());
        fractions(m, {1}, 2, file_circle + slot_area);
    });
    suite.run("two file circles in inches", [&] {
        const Drill drill{"$0 r40\nP 0.5 0.5 0 P 0 0\nP 0.25 0.5 0 P 0 0\n",
                          tool("PLATED", "0.04"),
                          ".plating_thickness=0.001\n"};
        auto result = synthetic({drill}, "INCH");
        require(bool(result), result.error);
        const auto& m = result.model;
        counts(m, 2, 0);
        require(m.vias[0].id == "D0:0" && m.vias[1].id == "D0:1" &&
                    m.vias[0].parse_index < m.vias[1].parse_index,
                "existing file circles need stable IDs and unique source indices");
        shape(m, m.vias[0], 12.7, 12.7, 1.016, 0, 0);
        shape(m, m.vias[1], 6.35, 12.7, 1.016, 0, 0);
        for (const auto& v : m.vias)
            require(v.plating_source == "file" && near(v.plating_thickness_m, 25.4e-6) &&
                        near(v.inner_radius_dbu * m.dbu_m, .0004826),
                    "inch drill plating was not converted to metres");
    });
    suite.run("existing file circle", [&] {
        const auto start = Clock::now();
        auto result = synthetic({{circle, plated.tools, plated.attributes}});
        require(bool(result), result.error);
        auto& m = result.model;
        describe(m, "ODB file circle import", start);
        counts(m, 1, 0);
        require(m.vias.front().id == "D0:0", "existing mapper circle was renamed");
        file_wall(m.vias.front(), m.dbu_m);
        const auto before = m;
        apply_map(m, root / "positive.json");
        same_holes(before, m);
    });
    suite.run("file slot and circle before mapping", [&] {
        auto result = synthetic({plated});
        require(bool(result), result.error);
        const auto& m = result.model;
        counts(m, 2, 0);
        shape(m, m.vias[0], 10, 5, 1, 1, 90);
        shape(m, m.vias[1], 5, 5, 1, 0, 0);
        require(m.vias[1].id == "D0:0" && m.vias[0].id != m.vias[1].id &&
                    m.vias[0].parse_index < m.vias[1].parse_index,
                "file slot collided with the existing circle");
        for (const auto& v : m.vias)
            file_wall(v, m.dbu_m);
        fractions(m, {1}, 2, file_pair);
    });
    suite.run("mixed layers, partial then complete then repeated map", [&] {
        const Drill first{"$0 oval2000x1000\nP 15 5 0 P 0 0\n"};
        const Drill last{"$0 r1000\nP 20 5 0 P 0 0\n"};
        auto result = synthetic({first, plated, last});
        require(bool(result), result.error);
        auto& m = result.model;
        counts(m, 2, 2);
        const auto pending = m.vias_missing_plating;
        const auto file = m.vias;
        require(pending[0].parse_index < file[0].parse_index &&
                    file[0].parse_index < file[1].parse_index &&
                    file[1].parse_index < pending[1].parse_index,
                "source indices must span all three drill layers");
        shape(m, pending[0], 15, 5, 1, 1, 0);
        shape(m, file[0], 10, 5, 1, 1, 90);
        shape(m, file[1], 5, 5, 1, 0, 0);
        shape(m, pending[1], 20, 5, 1, 0, 0);
        auto unchanged_file = [&](std::size_t offset) {
            for (std::size_t i = 0; i < file.size(); ++i) {
                const auto& via = m.vias[i + offset];
                same_site(file[i], via);
                file_wall(via, m.dbu_m);
                require(via.plating_reference == file[i].plating_reference,
                        "file reference changed");
            }
        };
        apply_map(m, variant(root, "@Top|Bottom#0.001", "0.000025"));
        counts(m, 3, 1);
        same_site(pending[0], m.vias_missing_plating[0]);
        unchanged_file(0);
        same_site(pending[1], m.vias[2]);
        mapped_wall(m.vias[2]);
        fractions(m, {1}, 3, file_pair + circle_area);

        const auto positive = root / "positive.json";
        apply_map(m, positive);
        counts(m, 4, 0);
        same_site(pending[0], m.vias[0]);
        unchanged_file(1);
        same_site(pending[1], m.vias[3]);
        mapped_wall(m.vias[0]);
        mapped_wall(m.vias[3]);
        std::set<std::string> ids;
        for (const auto& v : m.vias)
            require(ids.insert(v.id).second, "duplicate ID " + v.id);
        fractions(m, {1}, 4, file_pair + circle_area + slot_area);
        const auto complete = m;
        apply_map(m, positive);
        same_holes(complete, m);
    });
}
} // namespace

int main() {
    Suite suite;
    try {
        std::cout << std::setprecision(12);
        Temporary temp;
        const auto& root = temp.root;
        const auto positive = root / "positive.json";
        fs::copy_file(source / "tests/unit/test_import_odbpp_cross_model_vias/positive-map.json",
                      positive);
        write(root / "seven.json", "{" + materials + "}\n");
        const Boards raw{import_board(data / "kicad4l", true),
                         import_board(data / "kicad4l.tgz", true),
                         import_board(data / "kicad4l.ipc2581.xml", false)};
        board_cases(suite, raw, root);
        reversed_inputs(suite, root);
        map_cases(suite, raw, root);
        unsupported_cases(suite, positive);
        malformed_cases(suite, positive);
        transform_cases(suite, positive);
        mixed_cases(suite, root);
    } catch (const std::exception& e) {
        std::cerr << "FAIL test setup - " << e.what() << '\n';
        return 1;
    }
    std::cout << "Cross-model via cases passed=" << suite.passed << " failed=" << suite.failed
              << '\n';
    return suite.failed ? 1 : 0;
}
