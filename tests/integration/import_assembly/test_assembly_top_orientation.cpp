// IPC-2581 stackups list layers from one outer side to the other. The assembly import must map the
// side declared TOP to the +z end of the numeric stack (AttachSide::top) and BOTTOM to z = 0.
// Synthetic boards only; every file is written inside the build tree.
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {
struct Layer {
    std::string name, side, function, material;
    double thickness_mm;
};
struct Numeric {
    std::string name;
    double z0, z1;
    std::string material{}, metal{};
};

int failures = 0;
void require(bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}
// Fault injection: exchange the declared TOP/BOTTOM labels while every physical expectation
// below stays unchanged. The test must then fail.
bool swap_sides() {
    const char* v = std::getenv("CHIPCAE_ORIENTATION_SWAP_SIDES");
    return v && std::string(v) == "1";
}
std::string side_label(const std::string& side) {
    if (!swap_sides())
        return side;
    return side == "TOP" ? "BOTTOM" : side == "BOTTOM" ? "TOP" : side;
}
// Extra <Layer> definitions appended after the regular ones (e.g. a redefinition of a name).
std::vector<Layer> extra_definitions;
// Extra <StackupLayer> references appended after the regular stackup (e.g. a repeated name).
std::vector<Layer> extra_stackup;
std::string board_xml(const std::vector<Layer>& layers) {
    std::ostringstream o;
    o << "<?xml version=\"1.0\"?>\n<IPC-2581 revision=\"C\"><Ecad><CadData>\n";
    for (const auto& l : layers) {
        // An empty side omits the attribute entirely (missing mark).
        o << "<Layer name=\"" << l.name << "\" layerFunction=\"" << l.function << '"';
        if (!l.side.empty())
            o << " side=\"" << side_label(l.side) << '"';
        o << " polarity=\"POSITIVE\"/>\n";
    }
    for (const auto& l : extra_definitions)
        o << "<Layer name=\"" << l.name << "\" layerFunction=\"" << l.function << "\" side=\""
          << side_label(l.side) << "\" polarity=\"POSITIVE\"/>\n";
    o << "<Stackup><StackupGroup name=\"S\">\n";
    for (std::size_t i = 0; i < layers.size(); ++i) {
        o << "<StackupLayer layerOrGroupRef=\"" << layers[i].name << "\" thickness=\""
          << layers[i].thickness_mm << "\" tolPlus=\"0\" tolMinus=\"0\" sequence=\"" << i << '"';
        if (!layers[i].material.empty())
            o << " matDes=\"" << layers[i].material << '"';
        o << "/>\n";
    }
    for (std::size_t i = 0; i < extra_stackup.size(); ++i)
        o << "<StackupLayer layerOrGroupRef=\"" << extra_stackup[i].name << "\" thickness=\""
          << extra_stackup[i].thickness_mm << "\" tolPlus=\"0\" tolMinus=\"0\" sequence=\""
          << layers.size() + i << "\" matDes=\"" << extra_stackup[i].material << "\"/>\n";
    o << "</StackupGroup></Stackup>\n<Step name=\"board\"><Profile><Polygon><PolyBegin x=\"0\" "
         "y=\"0\"/><PolyStepSegment x=\"10\" y=\"0\"/><PolyStepSegment x=\"10\" y=\"5\"/>"
         "<PolyStepSegment x=\"0\" y=\"5\"/></Polygon></Profile>\n";
    int k = 0;
    for (const auto& l : layers) {
        if (l.function != "SIGNAL")
            continue;
        const int x0 = 1 + 4 * k++;
        o << "<LayerFeature layerRef=\"" << l.name << "\"><Set><Polygon><PolyBegin x=\"" << x0
          << "\" y=\"1\"/><PolyStepSegment x=\"" << x0 + 3 << "\" y=\"1\"/><PolyStepSegment x=\""
          << x0 + 3 << "\" y=\"3\"/><PolyStepSegment x=\"" << x0 << "\" y=\"3\"/></Polygon></Set>"
          << "</LayerFeature>\n";
    }
    o << "</Step></CadData></Ecad></IPC-2581>\n";
    return o.str();
}
void write(const fs::path& p, const std::string& text) {
    std::ofstream(p) << text;
}
std::string last_messages;
// Runs the production CLI; returns its exit status and the numeric layers bottom-up.
int import_board(const std::string& label,
                 const std::vector<Layer>& layers,
                 std::vector<Numeric>& numeric) {
    const char* build = std::getenv("CHIPCAE_BINARY_DIR");
    if (!build) {
        std::cerr << "CHIPCAE_BINARY_DIR is not set\n";
        std::exit(2);
    }
    const fs::path dir = fs::path(build) / "test-tmp" / "assembly_top_orientation" / label;
    fs::remove_all(dir);
    fs::create_directories(dir);
    write(dir / "board.xml", board_xml(layers));
    write(dir / "map.json", R"({"FR4":"fr4_eq","copper":"copper","LPI":"soldermask_lpi_eq"})");
    write(dir / "assembly.json",
          R"({"schema":"chipcae.assembly/0.1","board":{"path":"board.xml","format":"ipc2581",)"
          R"("material_map":"map.json"},"parts":[]})");
    std::string accept = R"({"accept":[)";
    bool first = true;
    for (const auto& l : layers)
        if (l.function == "SOLDERMASK") {
            accept += std::string(first ? "" : ",") + R"({"defect_id":"board/SolderMask%3A)" +
                      l.name + R"(/0","note":"synthetic mask is not modeled in assembly"})";
            first = false;
        }
    write(dir / "accept.json", accept + "]}");
    const auto cmd = (fs::path(build) / "kernel/chipcae-import").string() + " --assembly " +
                     (dir / "assembly.json").string() + " -o " + (dir / "out.stack.json").string() +
                     " --report " + (dir / "defects.json").string() + " --accept " +
                     (dir / "accept.json").string() + " > " + (dir / "run.log").string() + " 2>&1";
    const int status = std::system(cmd.c_str());
    numeric.clear();
    std::ifstream in(dir / "out.stack.json");
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    static const std::regex entry("\"name\":\"([^\"]+)\",\"thickness\":([-+0-9.eE]+)");
    double z = 0;
    std::size_t from = 0;
    // Each layer object ends with "name","thickness"; its material and copper metal precede it.
    auto last_value = [&](const std::string& key, std::size_t lo, std::size_t hi) {
        const std::string tag = "\"" + key + "\":\"";
        const auto at = json.rfind(tag, hi);
        if (at == std::string::npos || at < lo)
            return std::string();
        const auto begin = at + tag.size();
        return json.substr(begin, json.find('"', begin) - begin);
    };
    for (std::sregex_iterator it(json.begin(), json.end(), entry), end; it != end; ++it) {
        const double t = std::stod((*it)[2]);
        const auto at = static_cast<std::size_t>(it->position());
        numeric.push_back(
            {(*it)[1], z, z + t, last_value("material", from, at), last_value("metal", from, at)});
        from = at + static_cast<std::size_t>(it->length());
        z += t;
    }
    last_messages.clear();
    for (const auto* f : {"run.log", "defects.json"}) {
        std::ifstream m(dir / f);
        last_messages.append(std::istreambuf_iterator<char>(m), std::istreambuf_iterator<char>());
    }
    std::cerr << label << ": exit " << status << ", layers bottom-up:";
    for (const auto& n : numeric)
        std::cerr << ' ' << n.name << '[' << n.z0 << ',' << n.z1 << ']';
    std::cerr << '\n';
    return status;
}
// A rejected board must exit non-zero with INPUT_INVALID and the specific orientation reason.
void expect_rejected(const std::string& label,
                     const std::vector<Layer>& layers,
                     const std::string& reason) {
    std::vector<Numeric> got;
    const int status = import_board(label, layers, got);
    require(status != 0, label + ": import must be rejected");
    require(last_messages.find("INPUT_INVALID") != std::string::npos,
            label + ": INPUT_INVALID reported");
    require(last_messages.find(reason) != std::string::npos,
            label + ": reason '" + reason + "' reported");
}
bool close(double a, double b) {
    return std::abs(a - b) <= 1e-12 * std::max(1.0, std::max(std::abs(a), std::abs(b)));
}
void expect_order(const std::string& label,
                  const std::vector<Numeric>& got,
                  const std::vector<Numeric>& want) {
    require(got.size() == want.size(), label + ": layer count");
    for (std::size_t i = 0; i < std::min(got.size(), want.size()); ++i)
        require(got[i].name == want[i].name && close(got[i].z0, want[i].z0) &&
                    close(got[i].z1, want[i].z1),
                label + ": layer " + std::to_string(i) + " expected " + want[i].name + " [" +
                    std::to_string(want[i].z0) + ',' + std::to_string(want[i].z1) + "] got " +
                    (i < got.size() ? got[i].name + " [" + std::to_string(got[i].z0) + ',' +
                                          std::to_string(got[i].z1) + ']'
                                    : std::string("<none>")));
}
} // namespace

int main() {
#if !(defined(CHIPCAE_ENABLE_JSONCONS) && defined(CHIPCAE_ENABLE_ECAD))
    // chipcae-import --assembly rejects IPC-2581 boards without ECAD+JSONCONS (exit 7).
    std::cout << "SKIP: needs CHIPCAE_ENABLE_ECAD and CHIPCAE_ENABLE_JSONCONS\n";
    return 77;
#endif
    std::vector<Numeric> got;
    // 1. Asymmetric, listed TOP -> BOTTOM: TOP copper 6 um, core 40 um, BOTTOM copper 4 um.
    //    The 12 um / 8 um masks carry explicit sides but main does not restore masks in
    //    the assembly path, so they are accepted B-tier omissions and not numeric layers.
    const std::vector<Layer> asym = {{"F.Mask", "TOP", "SOLDERMASK", "LPI", .012},
                                     {"F.Cu", "TOP", "SIGNAL", "", .006},
                                     {"Core", "INTERNAL", "DIELECTRIC", "FR4", .040},
                                     {"B.Cu", "BOTTOM", "SIGNAL", "", .004},
                                     {"B.Mask", "BOTTOM", "SOLDERMASK", "LPI", .008}};
    require(import_board("asym_top_first", asym, got) == 0, "asym_top_first: import exit 0");
    expect_order(
        "asym_top_first", got, {{"B.Cu", 0, 4e-6}, {"Core", 4e-6, 44e-6}, {"F.Cu", 44e-6, 50e-6}});
    if (!got.empty())
        require(got.back().name == "F.Cu", "asym_top_first: TOP copper is the +z outer layer");

    // 2. Same board listed BOTTOM -> TOP keeps its source order.
    const std::vector<Layer> asym_rev = {asym[4], asym[3], asym[2], asym[1], asym[0]};
    require(import_board("asym_bottom_first", asym_rev, got) == 0,
            "asym_bottom_first: import exit 0");
    expect_order("asym_bottom_first",
                 got,
                 {{"B.Cu", 0, 4e-6}, {"Core", 4e-6, 44e-6}, {"F.Cu", 44e-6, 50e-6}});

    // 3. Symmetric thicknesses: only the layer names can reveal the orientation.
    const std::vector<Layer> sym = {{"F.Cu", "TOP", "SIGNAL", "", .006},
                                    {"Core", "INTERNAL", "DIELECTRIC", "FR4", .040},
                                    {"B.Cu", "BOTTOM", "SIGNAL", "", .006}};
    require(import_board("sym_top_first", sym, got) == 0, "sym_top_first: import exit 0");
    expect_order(
        "sym_top_first", got, {{"B.Cu", 0, 6e-6}, {"Core", 6e-6, 46e-6}, {"F.Cu", 46e-6, 52e-6}});

    // 4. Conservation across listing order: same layers, thicknesses, materials and metals.
    std::vector<Numeric> top_first, bottom_first;
    import_board("asym_top_first", asym, top_first);
    import_board("asym_bottom_first", asym_rev, bottom_first);
    require(top_first.size() == 3 && bottom_first.size() == 3, "conservation: three layers");
    if (!top_first.empty())
        require(close(top_first.back().z1, 50e-6), "conservation: total thickness 50 um");
    for (std::size_t i = 0; i < std::min(top_first.size(), bottom_first.size()); ++i)
        require(
            top_first[i].name == bottom_first[i].name &&
                close(top_first[i].z1 - top_first[i].z0, bottom_first[i].z1 - bottom_first[i].z0) &&
                top_first[i].material == bottom_first[i].material &&
                top_first[i].metal == bottom_first[i].metal && !top_first[i].material.empty(),
            "conservation: layer " + std::to_string(i) + " identical in both listings");
    for (const auto& n : top_first)
        require((n.name == "Core") == n.metal.empty(),
                "conservation: copper metal only on copper layers (" + n.name + ")");

    // 5. Contradictory or incomplete outer-side marks on directed input are rejected.
    auto with_sides = [](std::vector<Layer> layers, const std::vector<std::string>& sides) {
        for (std::size_t i = 0; i < layers.size(); ++i)
            layers[i].side = sides[i];
        return layers;
    };
    expect_rejected(
        "both_ends_top", with_sides(sym, {"TOP", "INTERNAL", "TOP"}), "both end layers are marked");
    expect_rejected("internal_end",
                    with_sides(sym, {"TOP", "INTERNAL", "INTERNAL"}),
                    "end layers must be marked TOP and BOTTOM");
    expect_rejected("missing_end",
                    with_sides(sym, {"TOP", "INTERNAL", ""}),
                    "end layers must be marked TOP and BOTTOM");
    expect_rejected("unknown_side",
                    with_sides(sym, {"TOP", "INTERNAL", "BACK"}),
                    "unsupported Layer/@side value 'BACK'");
    const std::vector<Layer> switch_back = {{"L1", "TOP", "SIGNAL", "", .006},
                                            {"D1", "INTERNAL", "DIELECTRIC", "FR4", .020},
                                            {"L2", "BOTTOM", "SIGNAL", "", .006},
                                            {"D2", "INTERNAL", "DIELECTRIC", "FR4", .020},
                                            {"L3", "TOP", "SIGNAL", "", .006},
                                            {"D3", "INTERNAL", "DIELECTRIC", "FR4", .020},
                                            {"L4", "BOTTOM", "SIGNAL", "", .006}};
    expect_rejected("switch_back", switch_back, "switch back");
    // A lone copper layer has no base dielectric and fails material mapping first.
    expect_rejected("single_layer",
                    {{"Core", "TOP", "DIELECTRIC", "FR4", .040}},
                    "a single stack layer cannot identify two outer sides");
    {
        std::vector<Numeric> none;
        const std::vector<Layer> masks_only = {asym[0], asym[4]};
        require(import_board("zero_layers", masks_only, none) != 0,
                "zero_layers: a board with no numeric layer is rejected");
    }

    // 6. Legacy compatibility: no TOP/BOTTOM mark anywhere keeps the source order. Orientation
    //    of such boards is UNVERIFIED and never counts as formal acceptance.
    require(
        import_board("legacy_all_internal",
                     with_sides(asym, {"INTERNAL", "INTERNAL", "INTERNAL", "INTERNAL", "INTERNAL"}),
                     got) == 0,
        "legacy_all_internal: import exit 0");
    expect_order("legacy_all_internal",
                 got,
                 {{"F.Cu", 0, 6e-6}, {"Core", 6e-6, 46e-6}, {"B.Cu", 46e-6, 50e-6}});

    // 7. The compatibility path is visibly marked; directed boards carry no mark.
    const std::string mark = "ORIENTATION_UNVERIFIED";
    auto report_text = [](const std::string& label) {
        const char* build = std::getenv("CHIPCAE_BINARY_DIR");
        std::ifstream in(fs::path(build) / "test-tmp" / "assembly_top_orientation" / label /
                         "defects.json");
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    import_board("legacy_all_internal",
                 with_sides(asym, {"INTERNAL", "INTERNAL", "INTERNAL", "INTERNAL", "INTERNAL"}),
                 got);
    require(last_messages.find("Warning: " + mark) != std::string::npos,
            "legacy_all_internal: stderr warning carries " + mark);
    require(report_text("legacy_all_internal").find(mark) != std::string::npos,
            "legacy_all_internal: defects report carries " + mark);
    require(import_board("legacy_no_side", with_sides(asym, {"", "", "", "", ""}), got) == 0,
            "legacy_no_side: import exit 0");
    require(report_text("legacy_no_side").find(mark) != std::string::npos,
            "legacy_no_side: defects report carries " + mark);
    // The marker is a fixed code plus board/layer identifiers, never an input path.
    {
        const std::string exact = "ORIENTATION_UNVERIFIED: code=NO_SIDE_MARKS board=board "
                                  "layers=F.Cu:MISSING,Core:MISSING,B.Cu:MISSING; source order "
                                  "kept, not valid for formal (RB1) acceptance";
        const auto text = report_text("legacy_no_side");
        require(text.find("\"message\":\"" + exact + "\"") != std::string::npos,
                "legacy_no_side: exact marker text in defects report");
        require(text.find("board.xml") == std::string::npos &&
                    text.find("test-tmp") == std::string::npos,
                "legacy_no_side: marker carries no input path");
    }
    import_board("asym_top_first", asym, got);
    require(last_messages.find(mark) == std::string::npos,
            "asym_top_first: directed board carries no " + mark);

    // 8. Ambiguous side association is rejected, never guessed.
    //    a) one layer name defined twice with different sides;
    extra_definitions = {{"B.Cu", "TOP", "SIGNAL", "", 0}};
    expect_rejected(
        "ambiguous_redefinition", sym, "layer name maps to conflicting Layer/@side definitions");
    //    b) the same definition repeated with an identical side stays unambiguous.
    extra_definitions = {{"B.Cu", "BOTTOM", "SIGNAL", "", 0}};
    require(import_board("repeated_same_side", sym, got) == 0, "repeated_same_side: exit 0");
    expect_order("repeated_same_side",
                 got,
                 {{"B.Cu", 0, 6e-6}, {"Core", 6e-6, 46e-6}, {"F.Cu", 46e-6, 52e-6}});
    extra_definitions.clear();
    //    c) a stackup listing one layer name twice (the import-side multi-match branch) is
    //       rejected before orientation, so no name can map to two numeric layers.
    extra_stackup = {{"Core", "", "DIELECTRIC", "FR4", .040}};
    expect_rejected("repeated_stackup_name", sym, "duplicate name");
    extra_stackup.clear();

    if (failures) {
        std::cerr << failures << " orientation check(s) failed\n";
        return 1;
    }
    std::cerr << "assembly_top_orientation: OK\n";
    return 0;
}
