#include "../../geometry/ecad/src/soldermask_opening_internal.hpp"
#include "chipcae/geometry/ecad/ipc2581.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

// Reserve a private directory so concurrent test processes never share map files.
struct ScopedMap {
    std::filesystem::path directory;
    ScopedMap() {
        std::random_device random;
        do {
            directory = std::filesystem::temp_directory_path() /
                        ("ikicad-map-" + std::to_string(random()) + "-" + std::to_string(random()));
        } while (!std::filesystem::create_directory(directory));
    }
    ~ScopedMap() { std::filesystem::remove_all(directory); }
    std::filesystem::path path() const { return directory / "map.json"; }
};

namespace ecad = chipcae::geometry::ecad;
static std::string dump_model_for_golden(const ecad::EcadModel& m) {
    std::ostringstream o;
    auto d = [&](double v) {
        char b[128];
        std::snprintf(b, sizeof(b), "%a", v);
        o << b << '\n';
    };
    auto str = [&](const std::string& v) { o << std::quoted(v) << '\n'; };
    auto pos = [&](const auto& p) { o << p[0] << '\n' << p[1] << '\n'; };
    auto poly = [&](const ecad::Polygon& p) {
        o << p.points.size() << '\n';
        for (auto& v : p.points)
            pos(v);
    };
    str(m.id);
    d(m.dbu_m);
    o << m.layers.size() << '\n';
    for (auto& l : m.layers) {
        str(l.name);
        str(l.material);
        str(l.function);
        d(l.thickness_m);
        o << l.copper << '\n' << l.polygons.size() << '\n';
        for (auto& p : l.polygons)
            poly(p);
    }
    poly(m.outline);
    o << m.report.unsupported.size() << '\n';
    for (auto& u : m.report.unsupported) {
        str(u.code);
        str(u.element);
        o << u.line << '\n';
    }
    o << m.vias.size() << '\n';
    for (auto& v : m.vias) {
        str(v.id);
        str(v.padstack);
        str(v.start_layer);
        str(v.end_layer);
        pos(v.position);
        d(v.outer_radius_dbu);
        d(v.inner_radius_dbu);
        o << v.dielectric_layers.size() << '\n';
        for (auto i : v.dielectric_layers)
            o << i << '\n';
    }
    o << m.components.size() << '\n';
    for (auto& c : m.components) {
        str(c.id);
        str(c.package);
        pos(c.position);
        d(c.rotation_degrees);
        o << c.mirror << '\n';
        poly(c.outline);
        o << c.pads.size() << '\n';
        for (auto& p : c.pads) {
            str(p.id);
            pos(p.position);
        }
    }
    o << m.via_fractions.size() << '\n';
    for (auto& f : m.via_fractions) {
        o << f.layer << '\n';
        for (auto v : f.lower)
            d(v);
        for (auto v : f.upper)
            d(v);
        d(f.fraction);
        o << f.via_count << '\n';
    }
    return o.str();
}
static bool golden_regression() {
    const auto root = std::filesystem::path(CHIPCAE_TEST_SOURCE_DIR);
    const ScopedMap temporary;
    const auto map = temporary.path();
    {
        std::ofstream out(map);
        out << R"({"FR4":"mat.fr4","copper":"mat.cu","copper_base":"mat.fr4"})";
    }
    for (auto board : {"board_2layer", "board_4layer", "board_arc"}) {
        auto r = ecad::read_ipc2581(root / "tests/integration/ecad/data" /
                                    (std::string(board) + ".xml"));
        if (!r)
            return false;
        for (auto stage : {"read", "mapped"}) {
            std::string error;
            if (std::string(stage) == "mapped" && !ecad::apply_material_map(r.model, map, &error)) {
                std::cerr << error << '\n';
                return false;
            }
            if (std::string(stage) == "mapped")
                for (const auto& layer : r.model.layers)
                    if (layer.copper && layer.metal != "mat.cu")
                        return false;
            auto path =
                root / "tests/unit/golden" / ("ipc_" + std::string(board) + "." + stage + ".txt");
            auto actual = dump_model_for_golden(r.model);
            std::ifstream in(path);
            std::string expected((std::istreambuf_iterator<char>(in)), {});
            if (!in || expected != actual) {
                std::istringstream a(actual), e(expected);
                std::string al, el;
                std::size_t line = 0;
                for (;;) {
                    ++line;
                    const bool has_actual = bool(std::getline(a, al));
                    const bool has_expected = bool(std::getline(e, el));
                    if (has_actual != has_expected || al != el || !has_actual)
                        break;
                }
                std::cerr << path << ": first differing line " << line << " expected [" << el
                          << "] actual [" << al << "]\n";
                return false;
            }
        }
    }
    std::filesystem::remove(map);
    return true;
}

static bool kicad_acceptance() {
    const auto root =
        std::filesystem::path(CHIPCAE_TEST_SOURCE_DIR) / "tests/integration/ecad/data/kicad_like";
    int failures = 0;
    auto check = [&](bool ok, const std::string& name) {
        std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
        if (!ok)
            ++failures;
    };
    auto read = [&](const char* name) {
        auto r = ecad::read_ipc2581(root / (std::string(name) + ".xml"));
        check(bool(r), std::string(name) + " import: " + r.error);
        return r;
    };
    for (auto name : {"conductor", "conductor_late"}) {
        auto r = read(name);
        const char* names[] = {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"};
        const double thickness[] = {0.035 * 0.001, 0.018 * 0.001, 0.020 * 0.001, 0.030 * 0.001};
        check(r.model.layers.size() == 4, "ipc_kicad_conductor count");
        for (std::size_t i = 0; i < r.model.layers.size() && i < 4; ++i) {
            const auto& l = r.model.layers[i];
            check(l.name == names[i] && l.copper && l.thickness_m == thickness[i] &&
                      l.polygons.empty(),
                  std::string("ipc_kicad_conductor ") + name + " " + names[i]);
        }
    }
    for (auto name :
         {"skip_nonstructural", "unknown_function", "soldermask_b", "unsupported_order"}) {
        auto r = read(name);
        std::vector<std::string> expected;
        std::size_t count = 1;
        if (std::string(name) == "skip_nonstructural" || std::string(name) == "unsupported_order")
            expected = {"SkippedLayer:F.Silkscreen:SILKSCREEN", "SkippedLayer:F.Paste:SOLDERPASTE"};
        if (std::string(name) == "skip_nonstructural")
            expected.push_back("SkippedLayer:B.Silkscreen:SILKSCREEN");
        if (std::string(name) == "soldermask_b" || std::string(name) == "unsupported_order")
            expected.push_back("SolderMask:B.Mask");
        if (std::string(name) == "unknown_function" || std::string(name) == "unsupported_order")
            expected.push_back("LayerFunction:FOO:Mystery");
        if (std::string(name) == "unknown_function")
            count = 2;
        if (std::string(name) == "unsupported_order") {
            expected.push_back("VendorExtension");
            expected.push_back("VendorExtension");
            expected.push_back("OtherExtension");
        }
        check(r.model.layers.size() == count, std::string("ipc_kicad_") + name + " retained count");
        if (!r.model.layers.empty()) {
            const auto& l = r.model.layers.back();
            check(l.name == "DIELECTRIC_1" && !l.copper && l.thickness_m == 0.1 * 0.001 &&
                      l.polygons.empty(),
                  std::string(name) + " retained dielectric unchanged");
        }
        check(r.model.report.unsupported.size() == expected.size(),
              std::string(name) + " unsupported count/dedup");
        for (std::size_t i = 0; i < expected.size() && i < r.model.report.unsupported.size(); ++i)
            check(r.model.report.unsupported[i].element == expected[i] &&
                      r.model.report.unsupported[i].code == "IMPORT_UNSUPPORTED_ELEMENT",
                  std::string(name) + " unsupported[" + std::to_string(i) + "] expected " +
                      expected[i]);
    }
    auto matrix = read("function_matrix");
    check(matrix.model.layers.size() == 7, "function matching retained count");
    for (std::size_t i = 0; i < matrix.model.layers.size() && i < 7; ++i)
        check(matrix.model.layers[i].copper == (i < 4),
              "function matching copper " + std::to_string(i));
    const std::vector<std::string> matrix_entries = {"SolderMask:mask",
                                                     "SkippedLayer:silk:legend",
                                                     "SkippedLayer:paste:pastemask",
                                                     "SkippedLayer:document:DOCUMENT",
                                                     "SkippedLayer:assembly:ASSEMBLY",
                                                     "SkippedLayer:court:COURTYARD",
                                                     "SkippedLayer:glue:GLUE",
                                                     "SkippedLayer:outline:BOARD_OUTLINE",
                                                     "SkippedLayer:drill:DRILL_CONDUCTOR",
                                                     "LayerFunction:SOLDERMASK_TOP:unknown"};
    check(matrix.model.report.unsupported.size() == matrix_entries.size(),
          "function matching unsupported count");
    for (std::size_t i = 0; i < matrix.model.report.unsupported.size() && i < matrix_entries.size();
         ++i)
        check(matrix.model.report.unsupported[i].element == matrix_entries[i],
              "function matching " + matrix_entries[i]);
    for (auto name : {"material_precedence", "nonmaterial_spec", "missing_spec"}) {
        auto r = read(name);
        check(r.model.layers.size() == 1 &&
                  r.model.layers[0].material ==
                      (std::string(name) == "material_precedence" ? "preferred" : ""),
              std::string(name) + " source material");
    }
    const ScopedMap temporary;
    const auto map = temporary.path();
    auto mapped =
        [&](const char* fixture, const char* json, bool success, const std::string& diagnostic) {
            auto r = read(fixture);
            {
                std::ofstream out(map);
                out << json;
            }
            if (std::string(fixture) == "dielectric_by_material")
                check(r.model.layers.size() == 1 && r.model.layers[0].material == "SiO2",
                      "ipc_kicad_dielectric_by_material source Spec first nonempty Property");
            std::string error;
            bool ok = ecad::apply_material_map(r.model, map, &error);
            check(ok == success && (success ? r.model.layers.size() == 1 &&
                                                  r.model.layers[0].material == "mapped"
                                            : error.find("MATERIAL_MAPPING_MISSING") == 0 &&
                                                  error.find(diagnostic) != std::string::npos),
                  std::string("ipc_kicad_") + fixture + " map " + json + " actual: " + error);
        };
    mapped("dielectric_by_material", R"({"SiO2":"mapped"})", true, "");
    mapped("dielectric_by_material", R"({"sio2":"mapped"})", true, "");
    mapped(
        "dielectric_by_material", R"({"SiO2":"mapped","sio2":"other","SIO2":"other"})", true, "");
    mapped("dielectric_by_material",
           R"({"sio2":"a","SIO2":"b"})",
           false,
           "DIELECTRIC_1 (tried: \"SiO2\", \"layer:DIELECTRIC_1\"; case-conflict: \"SIO2\", "
           "\"sio2\")");
    mapped("dielectric_by_layer", R"({"layer:DIELECTRIC_1":"mapped"})", true, "");
    auto r = read("all_missing");
    {
        std::ofstream out(map);
        out << "{}";
    }
    std::string error;
    const bool all_mapped = ecad::apply_material_map(r.model, map, &error);
    check(!all_mapped && error.find("MATERIAL_MAPPING_MISSING: 3 layer(s) unmapped:") == 0,
          "ipc_kicad_all_missing aggregate prefix: " + error);
    for (auto text : {"DIELECTRIC_1 (tried: \"SiO2\", \"layer:DIELECTRIC_1\")",
                      "DIELECTRIC_2 (tried: \"Resin\", \"layer:DIELECTRIC_2\")",
                      "DIELECTRIC_3 (tried: \"layer:DIELECTRIC_3\")"})
        check(error.find(text) != std::string::npos, std::string("ipc_kicad_all_missing ") + text);
    std::filesystem::remove(map);
    return failures == 0;
}

// Acceptance cases deliberately collect failures so one missing feature cannot hide another.
static ecad::EcadModel geometry_read(const std::filesystem::path& path) {
    auto r = ecad::read_ipc2581(path);
    if (!r)
        throw std::runtime_error("import failed: " + r.error);
    return std::move(r.model);
}
static ecad::EcadModel geometry_xml(const std::string& body,
                                    const std::string& dictionary = "",
                                    ecad::detail::SoldermaskOpeningContext* context = nullptr) {
    ScopedMap temporary;
    auto path = temporary.directory / "input.xml";
    {
        std::ofstream out(path);
        out << "<IPC-2581><CadHeader units='MILLIMETER'/><CadData>"
               "<Layer name='F.Cu' layerFunction='CONDUCTOR'/>"
               "<Stackup><StackupGroup><StackupLayer layerOrGroupRef='F.Cu' thickness='0.035'/>"
               "</StackupGroup></Stackup>"
            << dictionary << "<Step name='acceptance'><LayerFeature layerRef='F.Cu'><Set>" << body
            << "</Set></LayerFeature></Step></CadData></IPC-2581>";
    }
    if (!context)
        return geometry_read(path);
    auto imported = ecad::detail::read_ipc2581_openings(path, *context);
    if (!imported)
        throw std::runtime_error(imported.error);
    return std::move(imported.model);
}
static std::string geometry_line(int y, const std::string& desc) {
    return "<Line startX='1' startY='" + std::to_string(y) + "' endX='11' endY='" +
           std::to_string(y) + "'>" + desc + "</Line>";
}
static double geometry_area(const ecad::EcadModel& m, const std::string& name) {
    double result = 0;
    for (const auto& l : m.layers) {
        if (l.name != name)
            continue;
        for (const auto& p : l.polygons) {
            long double twice = 0;
            for (std::size_t i = 0; i < p.points.size(); ++i) {
                auto a = p.points[i], b = p.points[(i + 1) % p.points.size()];
                twice +=
                    static_cast<long double>(a[0]) * b[1] - static_cast<long double>(b[0]) * a[1];
            }
            result += std::abs(static_cast<double>(twice)) * m.dbu_m * m.dbu_m / 2;
        }
    }
    return result * 1e6; // mm^2
}
static bool geometry_acceptance() {
    const auto root =
        std::filesystem::path(CHIPCAE_TEST_SOURCE_DIR) / "tests/integration/ecad/data/kicad_like";
    const double pi = std::acos(-1.0);
    auto round_area = [&](double length, double width) {
        return length * width + pi * width * width / 4;
    };
    int failures = 0;
    std::string current;
    auto check = [&](bool ok, const std::string& detail) {
        if (!ok) {
            ++failures;
            std::cerr << "FAIL " << current << ": " << detail << '\n';
        }
    };
    auto area = [&](const ecad::EcadModel& m, double expected, const std::string& layer = "F.Cu") {
        const double actual = geometry_area(m, layer);
        check(std::abs(actual - expected) / expected <= 1e-3,
              layer + " area expected=" + std::to_string(expected) +
                  " actual=" + std::to_string(actual));
    };
    auto reports =
        [&](const ecad::EcadModel& m, std::set<std::string> expected, bool via_only = false) {
            std::set<std::string> actual;
            std::size_t count = 0;
            for (const auto& u : m.report.unsupported) {
                if (via_only && u.element.rfind("Via", 0) != 0)
                    continue;
                ++count;
                actual.insert(u.element);
                check(u.code == "IMPORT_UNSUPPORTED_ELEMENT", "unsupported code");
            }
            std::ostringstream detail;
            detail << "unsupported expected";
            for (const auto& e : expected)
                detail << " [" << e << ']';
            detail << " actual count=" << count;
            for (const auto& e : actual)
                detail << " [" << e << ']';
            check(actual == expected && count == expected.size(), detail.str());
        };
    auto run = [&](const char* name, auto test) {
        current = name;
        const int before = failures;
        try {
            test();
        } catch (const std::exception& e) {
            check(false, e.what());
        }
        std::cout << (before == failures ? "PASS " : "FAIL ") << name << '\n';
    };
    run("user-circle-stroke", [&] {
        const auto dictionary = [](const std::string& desc, const std::string& shape = "Circle") {
            return "<DictionaryLineDesc><EntryLineDesc id='L'><LineDesc lineWidth='0.2'/>"
                   "</EntryLineDesc></DictionaryLineDesc><DictionaryUser><EntryUser id='U'>"
                   "<UserSpecial><" +
                   shape + " diameter='2'>" + desc + "<FillDesc fillProperty='HOLLOW'/></" + shape +
                   "></UserSpecial></EntryUser></DictionaryUser>";
        };
        const std::string body =
            "<Pad padstackDefRef='P'><Location x='5' y='7'/><UserPrimitiveRef id='U'/></Pad>";
        const auto a = geometry_xml(body, dictionary("<LineDesc lineWidth='0.2'/>"));
        const auto b = geometry_xml(body, dictionary("<LineDescRef id='L'/>"));
        long double twice = 0;
        for (const auto& l : a.layers)
            for (const auto& p : l.polygons)
                for (std::size_t i = 0; i < p.points.size(); ++i) {
                    const auto u = p.points[i], v = p.points[(i + 1) % p.points.size()];
                    twice += static_cast<long double>(u[0]) * v[1] -
                             static_cast<long double>(v[0]) * u[1];
                }
        const double ring_area = std::abs(static_cast<double>(twice)) * a.dbu_m * a.dbu_m * 1e6 / 2;
        check(std::abs(ring_area / (pi * (1.1 * 1.1 - 0.9 * 0.9)) - 1) <= 1e-3,
              "hollow ring signed area");
        check(std::abs(geometry_area(a, "F.Cu") - geometry_area(b, "F.Cu")) <= 1e-10,
              "explicit/reference stroke equivalence");
        check(a.layers.front().polygons.size() == b.layers.front().polygons.size(),
              "explicit/reference contour count");
        for (std::size_t i = 0;
             i < a.layers.front().polygons.size() && i < b.layers.front().polygons.size();
             ++i)
            check(a.layers.front().polygons[i].points == b.layers.front().polygons[i].points,
                  "explicit/reference vertices");
        const auto wide = geometry_xml(body, dictionary("<LineDesc lineWidth='3'/>"));
        area(wide, pi * 2.5 * 2.5);
        for (const auto& layer : a.layers)
            for (const auto& polygon : layer.polygons)
                for (const auto& point : polygon.points) {
                    const double x = point[0] * a.dbu_m * 1e3;
                    const double y = point[1] * a.dbu_m * 1e3;
                    check(x >= 3.899 && x <= 6.101 && y >= 5.899 && y <= 8.101,
                          "user circle location offset");
                }
        for (const auto& desc : {std::string("<LineDescRef id='missing'/>"),
                                 std::string("<LineDesc lineWidth='0.2'/>")}) {
            const auto bad = geometry_xml(
                body,
                dictionary(desc, desc.find("missing") != std::string::npos ? "Circle" : "Unknown"));
            check(geometry_area(bad, "F.Cu") <= 1e-10, "invalid user geometry rejected");
            check(!bad.report.unsupported.empty(), "invalid reference/shape diagnostic retained");
        }
    });
    // These cases distinguish supported containers from unmodeled geometry and references.
    auto diagnostic_lines = [](const ecad::EcadModel& m, const std::string& tag) {
        std::vector<std::uint64_t> lines;
        for (const auto& u : m.report.unsupported)
            if (u.element.substr(0, u.element.find(':')) == tag)
                lines.push_back(u.line);
        return lines;
    };
    auto absent = [&](const ecad::EcadModel& m, const std::string& tag) {
        check(diagnostic_lines(m, tag).empty(), "no " + tag + " diagnostic");
    };
    auto present = [&](const ecad::EcadModel& m, const std::string& tag) {
        check(!diagnostic_lines(m, tag).empty(), "contains " + tag + " diagnostic");
    };
    auto no_copper = [&](const ecad::EcadModel& m) {
        for (const auto& layer : m.layers)
            check(layer.polygons.empty(), layer.name + " has no polygons");
    };
    run("ipc_pickup_source_evidence", [&] {
        const auto evidence = [&](const std::string& point, const std::string& extra = "") {
            const auto m = geometry_xml("",
                                        "<Package name='P'>" + point + "</Package>" +
                                            "<Component refDes='U' packageRef='P'>"
                                            "<Location x='1' y='2'/></Component>" +
                                            extra);
            for (const auto& u : m.report.unsupported)
                if (u.element == "PickupPoint")
                    return u.context;
            throw std::runtime_error("pickup source diagnostic was lost");
        };
        check(evidence("<PickupPoint x='0' y='0'/>") == "pickup-point",
              "placed package pickup is documented without creating geometry");
        for (const auto* bad : {"<PickupPoint x='nan' y='0'/>",
                                "<PickupPoint x='0'/>",
                                "<PickupPoint x='0' y='0' z='1'/>",
                                "<PickupPoint x='0' y='0'><Location x='0' y='0'/></PickupPoint>",
                                "<PickupPoint x='0' y='0'/><PickupPoint x='1' y='1'/>"})
            check(evidence(bad) != "pickup-point", "ambiguous pickup must block");
        check(evidence("<PickupPoint x='0' y='0'/>", "<Package name='P'/>") != "pickup-point",
              "duplicate package must block pickup evidence");
    });
    run("ipc_padstack_empty_owner_geometry", [&] {
        // A PadStackDef without a name must not lend an empty owner to its
        // PadstackPadDef geometry; otherwise Pads lacking padstackDefRef match it.
        const std::string defs =
            "<DictionaryStandard><EntryStandard id='C'><Circle diameter='0.1'/>"
            "</EntryStandard></DictionaryStandard><PadStackDef>"
            "<PadstackPadDef layerRef='F.Cu'><Location x='0' y='0'/>"
            "<StandardPrimitiveRef id='C'/></PadstackPadDef></PadStackDef>";
        const auto m =
            geometry_xml("<Pad><Location x='5' y='7'/><StandardPrimitiveRef id='C'/></Pad>", defs);
        bool compared = false;
        for (const auto& g : m.report.geometry_checks)
            compared |= g.context.find("compared=") != std::string::npos &&
                        g.context.find("compared=0") == std::string::npos;
        check(!compared, "empty-owner padstack geometry is never compared with a Pad");
        present(m, "PadstackPadDef");
        std::size_t refs = 0;
        for (const auto& u : m.report.unsupported)
            refs += u.element == "StandardPrimitiveRef";
        check(refs == 1, "one StandardPrimitiveRef diagnostic per definition reference");
    });
    run("ipc_padstack_conflict_evidence", [&] {
        const std::string defs =
            "<DictionaryStandard><EntryStandard id='C'><Circle diameter='0.1'/>"
            "</EntryStandard></DictionaryStandard>"
            "<DictionaryUser><EntryUser id='U'><UserSpecial><Circle diameter='0.1'>"
            "<LineDesc lineWidth='0.1'/><FillDesc fillProperty='HOLLOW'/></Circle>"
            "</UserSpecial></EntryUser></DictionaryUser><PadStackDef name='P'>"
            "<PadstackPadDef layerRef='F.Cu'><Location x='0' y='0'/>"
            "<UserPrimitiveRef id='U'/></PadstackPadDef></PadStackDef>";
        const auto m = geometry_xml("<Pad padstackDefRef='P'><Location x='5' y='7'/>"
                                    "<StandardPrimitiveRef id='C'/></Pad>",
                                    defs);
        const auto explicit_only =
            geometry_xml("<Pad><Location x='5' y='7'/><StandardPrimitiveRef id='C'/></Pad>",
                         "<DictionaryStandard><EntryStandard id='C'><Circle diameter='0.1'/>"
                         "</EntryStandard></DictionaryStandard>");
        check(std::abs(geometry_area(m, "F.Cu") - geometry_area(explicit_only, "F.Cu")) < 1e-10,
              "conflicting definition adds no copper to explicit Pad");
        absent(m, "PadstackPadDef");
        check(!m.report.geometry_checks.empty() &&
                  m.report.geometry_checks.front().code == "IMPORT_GEOMETRY_CHECK" &&
                  m.report.geometry_checks.front().context.find("compared=1") != std::string::npos,
              "successful padstack comparison evidence returned to caller");
        // IPC-2581C 8.2.3.10.3: the Pad Feature is its individual image.
        // The stack definition is linkage, not an additional copper image.
        const auto unresolved = geometry_xml("<Pad padstackDefRef='P'><Location x='5' y='7'/>"
                                             "<StandardPrimitiveRef id='UNKNOWN'/></Pad>",
                                             defs);
        present(unresolved, "PadstackPadDef");
        const auto ambiguous =
            geometry_xml("<Pad padstackDefRef='P'><Location x='5' y='7'/>"
                         "<StandardPrimitiveRef id='C'/><StandardPrimitiveRef id='C'/></Pad>",
                         defs);
        present(ambiguous, "PadstackPadDef");
        const auto transformed =
            geometry_xml("<Pad padstackDefRef='P'><Xform rotation='45' mirror='true'/>"
                         "<Location x='5' y='7'/><StandardPrimitiveRef id='C'/></Pad>",
                         defs);
        absent(transformed, "PadstackPadDef");
        area(transformed, geometry_area(explicit_only, "F.Cu"));
        auto wrong_layer = defs;
        wrong_layer.replace(wrong_layer.find("layerRef='F.Cu'"), 15, "layerRef='B.Cu'");
        const auto missing = geometry_xml("<Pad padstackDefRef='P'><Location x='5' y='7'/>"
                                          "<StandardPrimitiveRef id='C'/></Pad>",
                                          wrong_layer);
        bool no_instance = false;
        for (const auto& u : missing.report.unsupported)
            if (u.element == "PadstackPadDef")
                no_instance = u.context.find("padstack-no-copper-instance") == 0;
        check(no_instance, "definition on a different layer remains blocked");
        check(std::abs(geometry_area(missing, "F.Cu") - geometry_area(explicit_only, "F.Cu")) <
                  1e-10,
              "unmatched layer definition cannot add phantom copper");
    });
    run("ipc_uninstantiated_padstack_layer", [&] {
        const std::string defs =
            "<Layer name='B.Cu' layerFunction='CONDUCTOR'/>"
            "<Stackup><StackupGroup><StackupLayer layerOrGroupRef='B.Cu' thickness='0.035'/>"
            "</StackupGroup></Stackup>"
            "<DictionaryStandard><EntryStandard id='C'><Circle diameter='0.1'/>"
            "</EntryStandard></DictionaryStandard><PadStackDef name='P'>"
            "<PadstackPadDef layerRef='B.Cu' padUse='REGULAR'><Location x='0' y='0'/>"
            "<StandardPrimitiveRef id='C'/></PadstackPadDef></PadStackDef>";
        const std::string pad = "<Pad padstackDefRef='P'><Location x='5' y='7'/>"
                                "<StandardPrimitiveRef id='C'/></Pad>";
        const auto evidence = [](const auto& m, const std::string& tag) {
            for (const auto& u : m.report.unsupported)
                if (u.element == tag)
                    return u.context;
            return std::string{};
        };
        const auto m = geometry_xml(pad, defs);
        check(evidence(m, "PadstackPadDef") == "uninstantiated-padstack-layer",
              "unused declared layer retains definition evidence");
        check(evidence(m, "StandardPrimitiveRef") == "uninstantiated-padstack-layer",
              "unused primitive retains source evidence");
        const auto baseline = geometry_xml(pad,
                                           "<DictionaryStandard><EntryStandard id='C'>"
                                           "<Circle diameter='0.1'/></EntryStandard>"
                                           "</DictionaryStandard>");
        check(std::abs(geometry_area(m, "F.Cu") - geometry_area(baseline, "F.Cu")) < 1e-10,
              "unused definition preserves exact instance area");
        check(geometry_area(m, "B.Cu") < 1e-10, "template adds no opposite layer copper");
        const auto unused = geometry_xml("", defs);
        check(evidence(unused, "PadstackPadDef") != "uninstantiated-padstack-layer",
              "unreferenced owner remains blocked");
        auto unsupported_primitive = defs;
        unsupported_primitive.insert(unsupported_primitive.find("diameter='0.1'"), "mystery='1' ");
        check(evidence(geometry_xml(pad, unsupported_primitive), "PadstackPadDef") !=
                  "uninstantiated-padstack-layer",
              "unknown template primitive attribute blocks");
        auto mismatched_units = defs;
        mismatched_units.replace(
            mismatched_units.find("<DictionaryStandard>"), 20, "<DictionaryStandard units='INCH'>");
        check(evidence(geometry_xml(pad, mismatched_units), "PadstackPadDef") !=
                  "uninstantiated-padstack-layer",
              "template dictionary units must match");
        auto bad = defs;
        bad.replace(bad.find("padUse='REGULAR'"), 16, "padUse='OTHER'");
        check(evidence(geometry_xml(pad, bad), "PadstackPadDef") != "uninstantiated-padstack-layer",
              "unknown purpose remains blocked");
        auto unresolved = pad;
        unresolved.replace(unresolved.find("id='C'"), 6, "id='missing'");
        check(evidence(geometry_xml(unresolved, defs), "PadstackPadDef") !=
                  "uninstantiated-padstack-layer",
              "unresolved instance remains blocked");
        bad = defs;
        bad.insert(bad.find("padUse="), "unknown='1' ");
        check(evidence(geometry_xml(pad, bad), "PadstackPadDef") != "uninstantiated-padstack-layer",
              "unknown definition attribute remains blocked");
    });
    run("ipc_other_side_outline_separate", [&] {
        const auto make = [&](const std::string& extra = "") {
            return geometry_xml(
                "",
                "<DictionaryLineDesc><EntryLineDesc id='view-line'><LineDesc lineWidth='0.001'/>"
                "</EntryLineDesc></DictionaryLineDesc><Package name='P'>"
                "<Outline><Polygon><PolyBegin x='0' y='0'/><PolyStepSegment x='8' y='0'/>"
                "<PolyStepSegment x='8' y='6'/><PolyStepSegment x='0' y='6'/>"
                "</Polygon></Outline><OtherSideView " +
                    extra +
                    ">"
                    "<Outline><Polygon><PolyBegin x='1' y='1'/><PolyStepSegment x='3' y='1'/>"
                    "<PolyStepSegment x='3' y='4'/><PolyStepSegment x='1' y='4'/>"
                    "<PolyStepSegment x='1' y='1'/></Polygon><LineDescRef id='view-line'/>"
                    "</Outline></OtherSideView></Package><Component refDes='J' packageRef='P'>"
                    "<Xform rotation='90' mirror='true'/><Location x='10' y='20'/></Component>");
        };
        const auto m = make();
        check(m.components.size() == 1, "placed view component");
        check(m.components.front().outline.points.size() == 4,
              "opposite view must not be concatenated into primary outline");
        bool registered = false;
        for (const auto& u : m.report.unsupported)
            if (u.element == "OtherSideView")
                registered = u.context == "modeled-other-side-outline";
        check(registered, "distinct physical view retained with geometry evidence");
        check(!m.report.geometry_checks.empty() &&
                  m.report.geometry_checks.back().code == "IMPORT_COMPONENT_VIEW" &&
                  m.report.geometry_checks.back().line > 0,
              "successful view evidence returned to caller");
        const auto& side = m.components.front().other_side_outline;
        check(side.points.size() == 5, "closed opposite view saved separately");
        check(side.points.front() == std::array<std::int64_t, 2>{9000, 19000},
              "pre-mirrored view receives component mirror and rotation exactly once");
        check(std::abs(m.components.front().other_side_outline_width_m - 1e-6) < 1e-15,
              "opposite outline stroke retains source units");
        const auto bad = make("mystery='1'");
        for (const auto& u : bad.report.unsupported)
            if (u.element == "OtherSideView")
                check(u.context != "modeled-other-side-outline", "unknown view attribute blocks");
        no_copper(m);
    });
    run("ipc_outline_line_catalog_evidence", [&] {
        const auto catalog = [&](const std::string& description,
                                 const std::string& extra = "",
                                 const std::string& attributes = "") {
            return geometry_xml("",
                                "<DictionaryLineDesc" + attributes + "><EntryLineDesc id='L'>" +
                                    description + "</EntryLineDesc>" + extra +
                                    "</DictionaryLineDesc>"
                                    "<Package name='P'><Outline><Polygon><PolyBegin x='0' y='0'/>"
                                    "<PolyStepSegment x='2' y='0'/><PolyStepSegment x='2' y='2'/>"
                                    "<PolyStepSegment x='0' y='2'/></Polygon><LineDescRef id='L'/>"
                                    "</Outline></Package>");
        };
        const auto context = [](const auto& m, const std::string& name) {
            for (const auto& u : m.report.unsupported)
                if (u.element == name)
                    return u.context;
            return std::string{};
        };
        for (const auto* width : {"0", "0.001"}) {
            const auto m =
                catalog(std::string("<LineDesc lineWidth='") + width + "' lineEnd='ROUND'/>");
            check(context(m, "EntryLineDesc") == "outline-line-catalog" &&
                      context(m, "DictionaryLineDesc") == "outline-line-catalog",
                  "unique drawing-only line catalog keeps source evidence");
            no_copper(m);
        }
        for (const auto* bad : {"<LineDesc lineWidth='nan'/>",
                                "<LineDesc lineWidth='-1'/>",
                                "<LineDesc lineWidth='0.1' thermal='400'/>",
                                "<LineDesc lineWidth='0.1'><Location x='0' y='0'/></LineDesc>",
                                "<LineDesc lineWidth='0.1'/><LineDesc lineWidth='0.1'/>"})
            check(context(catalog(bad), "EntryLineDesc") != "outline-line-catalog",
                  "unknown or invalid line description blocks");
        check(context(catalog("<LineDesc lineWidth='0.1'/>",
                              "<EntryLineDesc id='L'><LineDesc lineWidth='0.1'/></EntryLineDesc>"),
                      "DictionaryLineDesc") != "outline-line-catalog",
              "duplicate line catalog key blocks");
        for (const auto* attributes : {" units='UNKNOWN'", " units='INCH'", " thermal='400'"})
            check(context(catalog("<LineDesc lineWidth='0.1'/>", "", attributes),
                          "DictionaryLineDesc") != "outline-line-catalog",
                  "unknown or conflicting dictionary units/attributes block");
    });
    const std::string square =
        "<Polygon><PolyBegin x='20' y='20'/><PolyStepSegment x='30' y='20'/>"
        "<PolyStepSegment x='30' y='30'/><PolyStepSegment x='20' y='30'/></Polygon>";
    const std::string disk = "<EntryStandard id='disk'><Circle diameter='1'/></EntryStandard>";
    auto pad = [](const std::string& id, int x) {
        return "<Pad padstackDefRef='artwork'><Location x='" + std::to_string(x) +
               "' y='20'/><StandardPrimitiveRef id='" + id + "'/></Pad>";
    };
    run("ipc_kicad10_user_special_fill", [&] {
        auto m = geometry_read(root / "board_kicad10/board.xml");
        area(m, 1400, "In2.Cu");
        area(m, 2 * round_area(10, .2) + round_area(10, .4) + pi / 2, "F.Cu");
        area(m, 2 * round_area(10, .2) + round_area(10, .4) + pi / 4, "B.Cu");
        for (const auto* tag : {"Circle", "UserSpecial", "Contour", "UserPrimitiveRef"})
            absent(m, tag);
        reports(m, {"ViaPlatingMissing:F.Cu:B.Cu:1", "ViaPlatingMissing:F.Cu:In1.Cu:1"}, true);
    });
    run("ipc_user_special_contour_line", [&] {
        auto m = geometry_xml("<Features><UserSpecial><Contour>" + square + "</Contour>" +
                              geometry_line(3, "<LineDesc lineWidth='0.2'/>") +
                              "</UserSpecial></Features>");
        area(m, 100 + round_area(10, .2));
        reports(m, {});
    });
    run("ipc_user_special_cutout_rejected", [&] {
        auto m = geometry_xml("<Features><UserSpecial><Contour>" + square +
                              "<Cutout><Polygon><PolyBegin x='22' y='22'/>"
                              "<PolyStepSegment x='24' y='22'/><PolyStepSegment x='23' y='24'/>"
                              "</Polygon></Cutout></Contour></UserSpecial></Features>");
        present(m, "Cutout");
    });
    run("ipc_pin_primitive_requires_placed_copper", [&] {
        const std::string defs =
            "<DictionaryStandard><EntryStandard id='D'><Circle diameter='2'/></EntryStandard>"
            "</DictionaryStandard><Package name='K'><Pin number='1'><Location x='1' y='2'/>"
            "<StandardPrimitiveRef id='D'/></Pin></Package>"
            "<Component refDes='U1' packageRef='K'><Location x='10' y='20'/></Component>";
        const std::string pad = "<Pad><Location x='11' y='22'/><StandardPrimitiveRef id='D'/>";
        const auto good = geometry_xml(pad + "<PinRef componentRef='U1' pin='1'/></Pad>", defs);
        absent(good, "StandardPrimitiveRef");
        area(good, pi);
        for (const auto* ref : {"<PinRef componentRef='U1' pin='wrong'/>",
                                "<PinRef componentRef='wrong' pin='1'/>",
                                ""}) {
            const auto bad = geometry_xml(pad + ref + "</Pad>", defs);
            present(bad, "StandardPrimitiveRef");
        }
        const auto shifted =
            geometry_xml("<Pad><Location x='12' y='22'/><StandardPrimitiveRef id='D'/>"
                         "<PinRef componentRef='U1' pin='1'/></Pad>",
                         defs);
        present(shifted, "StandardPrimitiveRef");
    });
    run("ipc_pin_circle_rotation_equivalence", [&] {
        const std::string defs =
            "<DictionaryStandard><EntryStandard id='D'><Circle diameter='2'/></EntryStandard>"
            "</DictionaryStandard><Package name='K'><Pin number='1'><Location x='0' y='0'/>"
            "<Xform rotation='45'/><StandardPrimitiveRef id='D'/></Pin></Package>"
            "<Component refDes='U1' packageRef='K'><Location x='11' y='22'/></Component>";
        const auto good =
            geometry_xml("<Pad><Location x='11' y='22'/><StandardPrimitiveRef id='D'/>"
                         "<PinRef componentRef='U1' pin='1'/></Pad>",
                         defs);
        absent(good, "StandardPrimitiveRef");
        area(good, pi);
        present(geometry_xml("<Pad><Location x='11.001' y='22'/><StandardPrimitiveRef id='D'/>"
                             "<PinRef componentRef='U1' pin='1'/></Pad>",
                             defs),
                "StandardPrimitiveRef");
    });
    run("ipc_pinref_copper_mask_pair", [&] {
        const std::string defs =
            "<DictionaryStandard><EntryStandard id='D'><Circle diameter='2'/></EntryStandard>"
            "</DictionaryStandard><PadStackDef name='P'/><Layer name='F.Mask' "
            "layerFunction='SOLDERMASK'/>"
            "<Package name='K'><Pin number='1'><Location x='1' y='2'/>"
            "<StandardPrimitiveRef id='D'/></Pin></Package>"
            "<Component refDes='U1' packageRef='K'><Location x='10' y='20'/></Component>";
        const auto pad = [](const std::string& location, const std::string& extra = "") {
            return "<Pad padstackDefRef='P'><Location x='" + location +
                   "' y='22'/><StandardPrimitiveRef id='D'/>" + extra +
                   "<PinRef componentRef='U1' pin='1'/></Pad>";
        };
        const auto body = [&](const std::string& copper,
                              const std::string& mask,
                              const std::string& mask_net = "") {
            return "</Set><Set net='GND'>" + copper +
                   "</Set></LayerFeature><LayerFeature layerRef='F.Mask'><Set" + mask_net + ">" +
                   mask + "</Set></LayerFeature><LayerFeature layerRef='F.Cu'><Set>";
        };
        const auto good = geometry_xml(body(pad("11"), pad("11")), defs);
        absent(good, "PinRef");
        area(good, pi);
        absent(geometry_xml(body(pad("11", "<Xform rotation='90' mirror='true'/>"),
                                 pad("11", "<Xform rotation='90' mirror='true'/>")),
                            defs),
               "PinRef");
        present(geometry_xml(body(pad("11"), pad("11")), defs + "<PadStackDef name='P'/>"),
                "PinRef");
        ecad::detail::SoldermaskOpeningContext context;
        const auto with_context = geometry_xml(body(pad("11"), pad("11")), defs, &context);
        absent(with_context, "PinRef");
        check(context.pin_copper.size() == 1 && context.pin_copper[0].net == "GND" &&
                  context.pin_copper[0].component == "U1" && context.pin_copper[0].pin == "1" &&
                  context.pin_copper[0].layer == "F.Cu" && !context.pin_copper[0].polygons.empty(),
              "source net bound to proven pin copper, mask creates no copper binding");
        ecad::detail::SoldermaskOpeningContext exported;
        const auto profile =
            "<Profile><Polygon><PolyBegin x='0' y='0'/><PolyStepSegment x='40' y='0'/>"
            "<PolyStepSegment x='40' y='40'/><PolyStepSegment x='0' y='40'/></Polygon></Profile>";
        auto restored =
            geometry_xml(body(pad("11"), pad("11")),
                         defs +
                             "<Stackup><StackupGroup><StackupLayer layerOrGroupRef='F.Mask' "
                             "thickness='0.01'/></StackupGroup></Stackup>" +
                             profile,
                         &exported);
        ScopedMap mapping;
        {
            std::ofstream out(mapping.path());
            out << R"({"layer:F.Mask":"mask_eq","soldermask_opening":"air_opening_reg"})";
        }
        std::string error;
        check(
            ecad::detail::restore_solder_masks_openings(restored, mapping.path(), exported, &error),
            error);
        check(ecad::detail::enabled_opening(&exported, "F.Mask") != nullptr,
              "paired mask enabled for subtraction");
        absent(restored, "StandardPrimitiveRef");
        area(restored, pi);
        check(exported.layers.at("F.Mask").openings.size() == 1,
              "one opening, independent of copper geometry");
        ecad::detail::SoldermaskOpeningContext conflict;
        auto conflicted =
            geometry_xml(body(pad("11"), pad("12")),
                         defs +
                             "<Stackup><StackupGroup><StackupLayer layerOrGroupRef='F.Mask' "
                             "thickness='0.01'/></StackupGroup></Stackup>" +
                             profile,
                         &conflict);
        check(ecad::detail::restore_solder_masks_openings(
                  conflicted, mapping.path(), conflict, &error),
              error);
        present(conflicted, "PinRef");
        present(conflicted, "StandardPrimitiveRef");
        check(conflict.pin_copper.empty(), "conflicted pair cannot create a net binding");
        const auto duplicate = geometry_xml(body(pad("11") + pad("11"), pad("11")), defs);
        present(duplicate, "PinRef");
        area(duplicate, pi);
        for (const auto& bad : {body(pad("11"), pad("12")),
                                body(pad("11"), ""),
                                body(pad("11"), pad("11"), " net='OTHER'"),
                                body(pad("11"), pad("11", "<Xform scaleFactor='2'/>")),
                                body(pad("11"), pad("11") + pad("11"))})
            present(geometry_xml(bad, defs), "PinRef");
    });
    run("ipc_padstack_layer_geometry", [&] {
        const std::string defs =
            "<DictionaryStandard><EntryStandard id='R'><RectCenter width='2' height='4'/>"
            "</EntryStandard></DictionaryStandard><PadStackDef name='P'>"
            "<PadstackPadDef layerRef='F.Cu'><Location x='1' y='0'/>"
            "<StandardPrimitiveRef id='R'/></PadstackPadDef></PadStackDef>";
        auto m = geometry_xml("<Pad padstackDefRef='P'><Location x='10' y='20'/>"
                              "<Xform rotation='90' mirror='true'/></Pad>",
                              defs);
        area(m, 8);
        absent(m, "PadstackPadDef");
        absent(m, "StandardPrimitiveRef");
        check(m.vias.empty(), "padstack artwork creates no drill");
        for (const auto& poly : m.layers.front().polygons)
            for (const auto& p : poly.points) {
                check(p[0] >= 8000 && p[0] <= 12000 && p[1] >= 18000 && p[1] <= 20000,
                      "definition offset is mirrored before instance rotation");
            }
        const auto wrong_layer =
            geometry_xml("<Pad padstackDefRef='P'><Location x='10' y='20'/></Pad>",
                         "<PadStackDef name='P'><PadstackPadDef layerRef='B.Cu'>"
                         "<StandardPrimitiveRef id='R'/></PadstackPadDef></PadStackDef>");
        no_copper(wrong_layer);
        present(wrong_layer, "PadstackPadDef");
        for (const auto* ref : {"missing", "R"}) {
            const auto bad =
                geometry_xml("<Pad padstackDefRef='P'><Location x='10' y='20'/></Pad>",
                             std::string("<PadStackDef name='P'><PadstackPadDef layerRef='F.Cu'>") +
                                 "<StandardPrimitiveRef id='" + ref +
                                 "'/><UnknownShape/>"
                                 "</PadstackPadDef></PadStackDef>");
            no_copper(bad);
            present(bad, "UnknownShape");
            present(bad, "StandardPrimitiveRef");
        }
    });
    run("ipc_padstack_user_hollow_and_equivalence", [&] {
        const std::string defs =
            "<DictionaryUser><EntryUser id='U'><UserSpecial><Circle diameter='2'>"
            "<LineDesc lineWidth='0.2'/><FillDesc fillProperty='HOLLOW'/></Circle>"
            "</UserSpecial></EntryUser></DictionaryUser><PadStackDef name='P'>"
            "<PadstackPadDef layerRef='F.Cu'><Location x='0' y='0'/>"
            "<UserPrimitiveRef id='U'/></PadstackPadDef></PadStackDef>";
        const std::string instance = "<Pad padstackDefRef='P'><Location x='5' y='7'/>";
        const auto implicit = geometry_xml(instance + "</Pad>", defs);
        const auto explicit_pad = geometry_xml(instance + "<UserPrimitiveRef id='U'/></Pad>", defs);
        long double twice = 0;
        for (const auto& polygon : implicit.layers.front().polygons)
            for (std::size_t i = 0; i < polygon.points.size(); ++i) {
                const auto a = polygon.points[i];
                const auto b = polygon.points[(i + 1) % polygon.points.size()];
                twice +=
                    static_cast<long double>(a[0]) * b[1] - static_cast<long double>(b[0]) * a[1];
            }
        const double signed_area =
            std::abs(static_cast<double>(twice)) * implicit.dbu_m * implicit.dbu_m * 1e6 / 2;
        check(std::abs(signed_area / (pi * (1.1 * 1.1 - .9 * .9)) - 1) <= 1e-3,
              "padstack HOLLOW signed copper area");
        check(std::abs(geometry_area(implicit, "F.Cu") - geometry_area(explicit_pad, "F.Cu")) <
                  1e-10,
              "equivalent explicit geometry is counted once");
        absent(implicit, "PadstackPadDef");
        absent(explicit_pad, "PadstackPadDef");
        auto displaced = defs;
        displaced.replace(displaced.find("x='0' y='0'"), 11, "x='1' y='0'");
        const auto mismatch =
            geometry_xml(instance + "<UserPrimitiveRef id='U'/></Pad>", displaced);
        present(mismatch, "PadstackPadDef");
        area(mismatch, geometry_area(explicit_pad, "F.Cu"));
        const auto duplicate = geometry_xml(instance + "</Pad>", defs + defs);
        present(duplicate, "PadstackPadDef");
        no_copper(duplicate);
    });
    run("ipc_padstackdef_user_primitive_silent", [&] {
        auto m =
            geometry_xml("",
                         "<PadStackDef name='P'><PadstackPadDef layerRef='F.Cu'>"
                         "<UserPrimitiveRef id='U'/></PadstackPadDef></PadStackDef>"
                         "<DictionaryUser><EntryUser id='U'><UserSpecial><Circle diameter='0.1'>"
                         "<LineDesc lineWidth='0.1'/><FillDesc fillProperty='HOLLOW'/>"
                         "</Circle></UserSpecial></EntryUser></DictionaryUser>");
        for (const auto* tag :
             {"UserPrimitiveRef", "UserSpecial", "Circle", "FillDesc", "LineDesc"})
            absent(m, tag);
        present(m, "PadstackPadDef");
        present(m, "EntryUser");
        present(m, "DictionaryUser");
        check(m.layers.size() == 1 && m.layers[0].name == "F.Cu", "F.Cu retained");
        no_copper(m);
    });
    run("ipc_user_primitive_instance_rejected", [&] {
        for (const auto& body : {std::string("<UserPrimitiveRef id='U'/>"),
                                 std::string("<Pad padstackDefRef='P'><Location x='0' y='0'/>"
                                             "<UserPrimitiveRef id='U'/></Pad>")}) {
            auto m = geometry_xml(body);
            present(m, "UserPrimitiveRef");
            no_copper(m);
        }
    });
    run("ipc_entry_user_polygon_rejected", [&] {
        const std::string triangle =
            "<Polygon><PolyBegin x='50' y='50'/><PolyStepSegment x='55' y='50'/>"
            "<PolyStepSegment x='50' y='55'/></Polygon>";
        const std::string prefix =
            "<IPC-2581><CadHeader units='MILLIMETER'/><CadData>"
            "<Layer name='F.Cu' layerFunction='CONDUCTOR'/>"
            "<StackupLayer layerOrGroupRef='F.Cu'/><Step><Profile>" +
            square + "</Profile><Package name='P'><Profile>" + square +
            "</Profile></Package><Component refDes='U1' packageRef='P'>"
            "<Location x='0' y='0'/></Component><LayerFeature layerRef='F.Cu'><Set>" +
            square + "</Set></LayerFeature>";
        const std::string suffix = "</Step></CadData></IPC-2581>";
        const std::string user = "\n<DictionaryUser><EntryUser id='U'>\n<UserSpecial><Contour>" +
                                 triangle + triangle +
                                 "</Contour></UserSpecial></EntryUser></DictionaryUser>";
        ScopedMap temporary;
        auto read = [&](const std::string& content) {
            const auto path = temporary.directory / "outline.xml";
            {
                std::ofstream out(path);
                out << content;
            }
            return geometry_read(path);
        };
        auto baseline = read(prefix + suffix);
        auto m = read(prefix + user + suffix);
        check(baseline.outline.points.size() == 4, "baseline has four outline vertices");
        check(m.outline.points == baseline.outline.points, "outline vertices and order unchanged");
        check(m.layers.size() == 1 && baseline.layers.size() == 1, "one copper layer retained");
        if (m.layers.size() == 1 && baseline.layers.size() == 1) {
            check(m.layers[0].polygons.size() == baseline.layers[0].polygons.size(),
                  "copper polygon count unchanged");
            if (m.layers[0].polygons.size() == baseline.layers[0].polygons.size())
                for (std::size_t i = 0; i < m.layers[0].polygons.size(); ++i)
                    check(m.layers[0].polygons[i].points == baseline.layers[0].polygons[i].points,
                          "copper vertices unchanged");
        }
        check(m.components.size() == 1 && baseline.components.size() == 1,
              "one package instance retained");
        if (m.components.size() == 1 && baseline.components.size() == 1)
            check(m.components[0].outline.points == baseline.components[0].outline.points,
                  "package outline unchanged");
        check(diagnostic_lines(m, "UserSpecial") == std::vector<std::uint64_t>{3},
              "multiple user polygons report UserSpecial once at its start line 3");
    });
    run("ipc_entry_user_geometry_contexts_and_cleanup", [&] {
        const std::string user_shape =
            "<Polygon><PolyBegin x='40' y='40'/><PolyStepSegment x='50' y='40'/>"
            "<PolyStepSegment x='50' y='50'/><PolyStepSegment x='40' y='50'/></Polygon>";
        const std::string user = "<DictionaryUser><EntryUser id='U'>\n<UserSpecial><Contour>" +
                                 user_shape + user_shape +
                                 "</Contour></UserSpecial>\n<UserSpecial>" + user_shape +
                                 "</UserSpecial></EntryUser></DictionaryUser>";
        auto copper = geometry_xml(user + square);
        area(copper, 100);
        check(copper.layers.size() == 1 && copper.layers[0].polygons.size() == 1,
              "dictionary polygons never enter copper; following ordinary Polygon does");
        check(diagnostic_lines(copper, "UserSpecial") == std::vector<std::uint64_t>({2, 3}),
              "each UserSpecial reports once at its own start line");
        auto package = geometry_xml(
            "",
            "<Package name='P'>" + user +
                "</Package>"
                "<Component refDes='U1' packageRef='P'><Location x='0' y='0'/></Component>");
        check(package.components.size() == 1, "package instance retained");
        if (package.components.size() == 1)
            check(package.components[0].outline.points.empty(),
                  "dictionary polygons never enter package outline");
        no_copper(package);
        auto siblings =
            geometry_xml("<UserSpecial/><UserSpecial><Other><Contour/></Other></UserSpecial>");
        present(siblings, "Contour"); // Only a direct Contour child is supported.
    });
    run("ipc_standard_circle_modeled_silent", [&] {
        auto m =
            geometry_xml(pad("disk", 20) + geometry_line(3, "<LineDesc lineWidth='0.2'/>"), disk);
        area(m, pi / 4 + round_area(10, .2));
        absent(m, "Circle");
        absent(m, "EntryStandard");
        absent(m, "StandardPrimitiveRef");
        check(m.vias.empty(), "artwork creates no drilled via");
    });
    run("ipc_standard_circle_unmodeled_ref", [&] {
        auto direct = geometry_xml("\n<StandardPrimitiveRef id='disk'/>\n", disk);
        check(diagnostic_lines(direct, "Circle") == std::vector<std::uint64_t>{2},
              "Set reference reports Circle at reference line 2");
        present(direct, "StandardPrimitiveRef");
        no_copper(direct);
        auto forward = geometry_xml("\n" + pad("disk", 20) + "\n" + disk);
        check(diagnostic_lines(forward, "Circle") == std::vector<std::uint64_t>{2},
              "forward Pad reference reports Circle at reference line 2");
        present(forward, "StandardPrimitiveRef");
        no_copper(forward); // Forward circle modeling is deliberately outside this feature.
        for (const auto& definition :
             {std::string("<Package name='P'><Pin number='1'>"
                          "<StandardPrimitiveRef id='disk'/></Pin></Package>"),
              std::string("<PadStackDef name='P'><PadstackPadDef layerRef='F.Cu'>"
                          "<StandardPrimitiveRef id='disk'/></PadstackPadDef></PadStackDef>")}) {
            auto m = geometry_xml("", disk + definition);
            absent(m, "Circle");
            present(m, "StandardPrimitiveRef");
            no_copper(m);
        }
    });
    run("ipc_standard_circle_repeated_modeled", [&] {
        auto m = geometry_xml(pad("disk", 20) + pad("disk", 30), disk);
        area(m, pi / 2);
        absent(m, "Circle");
        check(m.vias.empty(), "two artwork pads create no drilled vias");
    });
    run("ipc_standard_circle_reference_line_dedup", [&] {
        auto two_lines =
            geometry_xml("\n" + pad("disk", 20) + "\n" + pad("disk", 30) + "\n" + disk);
        check(diagnostic_lines(two_lines, "Circle") == std::vector<std::uint64_t>({2, 3}),
              "forward references report Circle on both lines in ascending order");
        no_copper(two_lines);
        auto same_line = geometry_xml("\n" + pad("disk", 20) + pad("disk", 30) + "\n" + disk);
        check(diagnostic_lines(same_line, "Circle") == std::vector<std::uint64_t>{2},
              "same id and line report Circle exactly once");
        no_copper(same_line);
    });
    run("ipc_standard_circle_unknown_and_case_sensitive_id", [&] {
        for (const auto& id : {"missing", "DISK"}) {
            auto m = geometry_xml(pad(id, 20), disk);
            absent(m, "Circle");
            present(m, "StandardPrimitiveRef");
            no_copper(m);
        }
    });
    run("ipc_user_special_empty_and_scope_cleanup", [&] {
        auto m = geometry_xml("<UserSpecial/><UserSpecial><Contour/></UserSpecial>");
        no_copper(m);
        reports(m, {});
        auto dictionary = geometry_xml(
            "", "<DictionaryUser><EntryUser id='U'><UserSpecial/></EntryUser></DictionaryUser>");
        no_copper(dictionary);
        reports(dictionary, {"DictionaryUser", "EntryUser"});
        auto siblings = geometry_xml("<UserSpecial><Contour/></UserSpecial><Contour/>" + square);
        area(siblings, 100);
        reports(siblings, {"Contour"});
        for (const auto& context : {std::string("<UserSpecial/>"),
                                    std::string("<Package name='P'><UserSpecial/></Package>")}) {
            auto outside = geometry_xml("", context);
            present(outside, "UserSpecial");
            no_copper(outside);
        }
    });
    run("ipc_user_special_skipped_and_missing_layer", [&] {
        for (const auto& name : {std::string("Edge.Cuts"), std::string("missing")}) {
            auto m = geometry_xml("",
                                  "<Layer name='Edge.Cuts' layerFunction='BOARD_OUTLINE'/>"
                                  "<StackupLayer layerOrGroupRef='Edge.Cuts'/>"
                                  "<LayerFeature layerRef='" +
                                      name + "'><Set><UserSpecial><Contour>" + square +
                                      "</Contour></UserSpecial></Set></LayerFeature>");
            no_copper(m);
            absent(m, "UserSpecial");
            absent(m, "Contour");
            present(m, "SkippedLayer");
        }
    });
    run("ipc_standard_circle_skipped_and_missing_layer", [&] {
        for (const auto& name : {std::string("Edge.Cuts"), std::string("missing")}) {
            auto m = geometry_xml("",
                                  disk +
                                      "<Layer name='Edge.Cuts' layerFunction='BOARD_OUTLINE'/>"
                                      "<StackupLayer layerOrGroupRef='Edge.Cuts'/>\n"
                                      "<LayerFeature layerRef='" +
                                      name + "'><Set>" + pad("disk", 20) + "</Set></LayerFeature>");
            no_copper(m);
            check(diagnostic_lines(m, "Circle") == std::vector<std::uint64_t>{2},
                  "unmodeled reference on excluded layer reports Circle at line 2");
        }
    });
    run("ipc_standard_circle_soldermask_metadata", [&] {
        const std::string mask = "<Layer name='F.Mask' layerFunction='SOLDERMASK'/>";
        for (const bool late_definition : {false, true}) {
            auto m = geometry_xml("",
                                  (late_definition ? std::string{} : disk + mask) +
                                      "<StackupLayer layerOrGroupRef='F.Mask'/>\n"
                                      "<LayerFeature layerRef='F.Mask'><Set>" +
                                      pad("disk", 20) +
                                      "<StandardPrimitiveRef id='disk'/>"
                                      "</Set></LayerFeature>" +
                                      (late_definition ? disk + mask : std::string{}));
            no_copper(m);
            absent(m, "Circle");
            present(m, "SolderMask");
            present(m, "StandardPrimitiveRef");
        }
        auto missing = geometry_xml("",
                                    disk + mask + "<LayerFeature layerRef='F.Mask'><Set>" +
                                        pad("disk", 20) + "</Set></LayerFeature>");
        no_copper(missing);
        absent(missing, "SolderMask");
        present(missing, "Circle"); // No retained or explicitly omitted stackup layer.
        auto bare = geometry_xml("",
                                 mask + "<StackupLayer layerOrGroupRef='F.Mask'/>"
                                        "<LayerFeature layerRef='F.Mask'><Circle/></LayerFeature>");
        no_copper(bare);
        present(bare, "Circle");
        present(bare, "SolderMask");
    });
    run("ipc_user_special_unsupported_shapes_preserved", [&] {
        auto bare = geometry_xml("<Circle/><Contour/>");
        reports(bare, {"Circle", "Contour"});
        auto m = geometry_xml("<UserSpecial><Circle/><RectCenter/><Oval/>"
                              "<Contour><PolyStepCurve/></Contour></UserSpecial>");
        for (const auto* tag : {"Circle", "RectCenter", "Oval", "PolyStepCurve"})
            present(m, tag);
        auto standard = geometry_xml("", "<EntryStandard id='oval'><Oval/></EntryStandard>");
        present(standard, "Oval");
        no_copper(standard);
    });
    run("ipc_user_special_case_and_exact_parent", [&] {
        auto m = geometry_xml("<userspecial/><USERSPECIAL/><UserSpecialExtra/>"
                              "<UserSpecial><contour/><CONTOUR/><ContourExtra/></UserSpecial>");
        reports(m,
                {"userspecial",
                 "USERSPECIAL",
                 "UserSpecialExtra",
                 "contour",
                 "CONTOUR",
                 "ContourExtra"});
        for (const auto* parent : {"padstackpaddef", "PadstackPadDefExtra", "Other"}) {
            auto ref = geometry_xml(
                "", std::string("<") + parent + "><UserPrimitiveRef id='U'/></" + parent + ">");
            present(ref, "UserPrimitiveRef");
        }
        auto nested = geometry_xml("",
                                   "<PadStackDef name='P'><PadstackPadDef>"
                                   "<Other><UserPrimitiveRef id='U'/></Other>"
                                   "</PadstackPadDef></PadStackDef>");
        present(nested, "UserPrimitiveRef");
    });
    run("ipc_user_special_arc_matches_bare", [&] {
        for (const auto* end : {"ROUND", "SQUARE"}) {
            const std::string arc =
                "<Arc startX='0' startY='100' endX='200' endY='100' centerX='100' "
                "centerY='100' clockwise='false'><LineDesc lineWidth='2' lineEnd='" +
                std::string(end) + "'/></Arc>";
            auto bare = geometry_xml(arc);
            auto wrapped = geometry_xml("<UserSpecial>" + arc + "</UserSpecial>");
            area(bare, pi * 200 + pi);
            area(wrapped, pi * 200 + pi);
            const std::set<std::string> expected =
                std::string(end) == "ROUND"
                    ? std::set<std::string>{}
                    : std::set<std::string>{"LineEndUnsupported:F.Cu:SQUARE"};
            reports(bare, expected);
            reports(wrapped, expected);
        }
    });
    run("ipc_duplicate_lines_union", [&] {
        const auto line = geometry_line(1, "<LineDesc lineWidth='0.4'/>");
        auto model = geometry_xml(line + line);
        check(model.layers.size() == 1 && model.layers[0].polygons.size() == 1,
              "identical lines merge into one polygon");
        area(model, round_area(10, .4));
        reports(model, {});
    });
    run("ipc_explicit_pad_without_padstack", [&] {
        const std::string dictionary =
            "<EntryStandard id='disk'><Circle diameter='1'/></EntryStandard>";
        const std::string pad = "<Pad><Location x='2' y='3'/>"
                                "<StandardPrimitiveRef id='disk'/></Pad>";
        const auto model = geometry_xml(pad + pad, dictionary);
        area(model, pi / 4);
        absent(model, "StandardPrimitiveRef");
        check(model.vias.empty(), "explicit artwork without padstack is not a drilled via");
        const auto unknown = geometry_xml(
            "<Pad><Location x='2' y='3'/><StandardPrimitiveRef id='unknown'/></Pad>", dictionary);
        present(unknown, "StandardPrimitiveRef");
        no_copper(unknown);
    });
    run("ipc_circle_pad_unknown_transform_rejected", [&] {
        const std::string dictionary =
            "<EntryStandard id='disk'><Circle diameter='1'/></EntryStandard>";
        for (const auto* transform : {"<Xform scaleFactor='2'/>",
                                      "<Xform rotation='invalid'/>",
                                      "<Xform mirror='UNKNOWN'/>"}) {
            const auto model =
                geometry_xml(std::string("<Pad padstackDefRef='artwork'><Location x='2' y='3'/>") +
                                 transform + "<StandardPrimitiveRef id='disk'/></Pad>",
                             dictionary);
            present(model, "StandardPrimitiveRef");
            no_copper(model);
        }
    });
    run("ipc_pad_artwork_before_stackup", [&] {
        ScopedMap temporary;
        const auto path = temporary.directory / "forward-pad.xml";
        {
            std::ofstream out(path);
            out << "<IPC-2581><CadHeader units='MILLIMETER'/><CadData>"
                   "<EntryStandard id='disk'><Circle diameter='1'/></EntryStandard>"
                   "<Step><LayerFeature layerRef='F.Cu'><Set>"
                   "<Pad padstackDefRef='artwork'><Location x='2' y='3'/>"
                   "<StandardPrimitiveRef id='disk'/></Pad>"
                << geometry_line(3, "<LineDesc lineWidth='0.2'/>")
                << "</Set></LayerFeature></Step>"
                   "<StackupLayer layerOrGroupRef='mask'/>"
                   "<StackupLayer layerOrGroupRef='F.Cu'/>"
                   "<Layer name='mask' layerFunction='SOLDERMASK'/>"
                   "<Layer name='F.Cu' layerFunction='CONDUCTOR'/>"
                   "</CadData></IPC-2581>";
        }
        auto model = geometry_read(path);
        check(model.layers.size() == 1 && model.layers[0].name == "F.Cu" &&
                  model.layers[0].polygons.size() == 1,
              "forward pad and trace merge on compacted copper layer");
        // Compare with the same artwork parsed after its layer has been indexed.
        auto baseline =
            geometry_xml("<Pad padstackDefRef='artwork'><Location x='2' y='3'/>"
                         "<StandardPrimitiveRef id='disk'/></Pad>" +
                             geometry_line(3, "<LineDesc lineWidth='0.2'/>"),
                         "<EntryStandard id='disk'><Circle diameter='1'/></EntryStandard>");
        area(model, geometry_area(baseline, "F.Cu"));
        check(geometry_area(model, "F.Cu") > round_area(10, .2),
              "forward pad contributes copper area");
        check(model.vias.empty(), "pad artwork creates no drilled vias");
    });
    run("ipc_pad_union_preserves_unrelated_trace", [&] {
        const auto artwork = "<Pad padstackDefRef='artwork'><Location x='0' "
                             "y='0'/><StandardPrimitiveRef id='disk'/></Pad>" +
                             geometry_line(5, "<LineDesc lineWidth='0.4'/>") +
                             "<Line startX='0' startY='0' endX='0.2' endY='0'>"
                             "<LineDesc lineWidth='0.2'/></Line>";
        const std::string dictionary =
            "<EntryStandard id='disk'><Circle diameter='1'/></EntryStandard>";
        const auto baseline = geometry_xml(artwork, dictionary);
        const auto filtered = geometry_xml(
            artwork + "<Polygon/>"
                      "<Polygon><PolyBegin x='2' y='2'/></Polygon>"
                      "<Polygon><PolyBegin x='2' y='2'/><PolyStepSegment x='3' y='3'/></Polygon>"
                      "<Polygon><PolyBegin x='2' y='2'/><PolyStepSegment x='3' y='3'/>"
                      "<PolyStepSegment x='4' y='4'/></Polygon>"
                      "<Polygon><PolyBegin x='2' y='2'/><PolyStepSegment x='2.001' y='2'/>"
                      "<PolyStepSegment x='2' y='2.001'/></Polygon>",
            dictionary);
        for (const auto* model : {&baseline, &filtered}) {
            check(model->layers.size() == 1 && model->layers[0].polygons.size() == 2,
                  "pad and unrelated trace remain separate");
            area(*model, pi / 4 + round_area(10, .4));
            if (model->layers.size() == 1) {
                for (const auto& polygon : model->layers[0].polygons) {
                    check(polygon.points.size() >= 3, "union emits valid rings");
                    if (polygon.points.size() < 3)
                        continue;
                    auto isolated = *model;
                    isolated.layers[0].polygons = {polygon};
                    area(isolated, polygon.points.front()[1] > 1000 ? round_area(10, .4) : pi / 4);
                }
            }
        }
    });
    run("ipc_inline_linedesc_with_id", [&] {
        auto m = geometry_read(root / "inline_linedesc_with_id.xml");
        check(m.layers.size() == 1 && m.layers[0].polygons.size() == 2, "both lines appear");
        area(m, 2 * round_area(10, .4));
        if (m.layers.size() == 1 && m.layers[0].polygons.size() == 2) {
            auto isolated = m;
            for (const auto& polygon : m.layers[0].polygons) {
                isolated.layers[0].polygons = {polygon};
                area(isolated, round_area(10, .4));
            }
        }
        reports(m, {});
    });
    run("ipc_inline_priority_and_zero_width", [&] {
        auto m =
            geometry_xml(geometry_line(1, "<LineDesc lineWidth='0.4'/><LineDescRef id='W'/>") +
                             geometry_line(3, "<LineDescRef id='W'/><LineDesc lineWidth='0'/>") +
                             geometry_line(5, "<LineDesc/>"),
                         "<LineDesc id='W' lineWidth='0.2'/>");
        area(m, round_area(10, .4));
        reports(m, {"LineWidthMissing:F.Cu"});
    });
    run("ipc_round_coincident_endpoints", [&] {
        auto m = geometry_xml("<Line startX='1' startY='1' endX='1' endY='1'>"
                              "<LineDesc lineWidth='0.4' lineEnd='round'/></Line>");
        area(m, round_area(0, .4));
        reports(m, {});
    });
    run("ipc_linedesc_forward_reference", [&] {
        auto m = geometry_xml(geometry_line(1, "<LineDescRef id='LATER'/>") +
                              geometry_line(3, "<LineDesc id='LATER' lineWidth='0.4'/>"));
        area(m, 2 * round_area(10, .4));
        reports(m, {});
    });
    run("ipc_report_first_problem_order", [&] {
        auto m = geometry_xml(geometry_line(1, "") + "<VendorExtension/>" + geometry_line(3, "") +
                              geometry_line(5, "<LineDescRef id='NOPE'/>"));
        reports(m, {"LineWidthMissing:F.Cu", "VendorExtension", "LineDescMissing:NOPE"});
        check(m.report.unsupported.size() == 3 &&
                  m.report.unsupported[0].element == "LineWidthMissing:F.Cu" &&
                  m.report.unsupported[1].element == "VendorExtension" &&
                  m.report.unsupported[2].element == "LineDescMissing:NOPE",
              "deferred reports retain first-problem order");
    });
    run("ipc_line_width_missing", [&] {
        auto m = geometry_xml(geometry_line(1, "") + geometry_line(3, "") +
                              geometry_line(5, "<LineDesc id='valid' lineWidth='0.4'/>"));
        check(m.layers.size() == 1 && m.layers[0].polygons.size() == 1, "only valid line appears");
        area(m, round_area(10, .4));
        reports(m, {"LineWidthMissing:F.Cu"});
    });
    run("ipc_linedesc_duplicate", [&] {
        auto m = geometry_xml(
            geometry_line(1, "<LineDesc id='W1' lineWidth='0.4'/>") +
                geometry_line(3, "<LineDescRef id='W1'/>") +
                geometry_line(5, "<LineDesc id='W1' lineWidth='0.6'/>"),
            "<DictionaryLineDesc><LineDesc id='W1' lineWidth='0.2'/></DictionaryLineDesc>");
        area(m, round_area(10, .4) + round_area(10, .2) + round_area(10, .6));
        // The dictionary wrapper remains an unrelated unsupported XML element.
        reports(m, {"DictionaryLineDesc", "LineDescDuplicate:W1"});
    });
    run("ipc_linedesc_missing", [&] {
        auto m = geometry_xml(geometry_line(1, "<LineDescRef id='NOPE'/>") +
                              geometry_line(3, "<LineDescRef id='NOPE'/>"));
        check(m.layers.size() == 1 && m.layers[0].polygons.empty(),
              "missing references draw no polygons");
        reports(m, {"LineDescMissing:NOPE"});
    });
    for (const auto& end : {std::string("square"),
                            std::string("flat"),
                            std::string("unknown"),
                            std::string("round")}) {
        run(("ipc_line_end_" + end).c_str(), [&] {
            auto m =
                geometry_read(root / ("line_end_" + (end == "unknown" ? "foo" : end) + ".xml"));
            area(m, end == "square" ? 10.4 * .4 : end == "flat" ? 10 * .4 : round_area(10, .4));
            reports(m,
                    end == "unknown" ? std::set<std::string>{"LineEndUnsupported:F.Cu:FOO"}
                                     : std::set<std::string>{});
        });
    }
    for (bool square : {false, true}) {
        run(square ? "ipc_arc_square_as_round" : "ipc_arc_round", [&] {
            auto m = geometry_read(root / (square ? "arc_square.xml" : "arc_round.xml"));
            area(m, pi * 100 * 2 + pi);
            reports(m,
                    square ? std::set<std::string>{"LineEndUnsupported:F.Cu:SQUARE"}
                           : std::set<std::string>{});
        });
    }
    run("ipc_kicad_inline_linedesc", [&] {
        auto m = geometry_read(root / "board_kicad10/board.xml");
        check(m.layers.size() == 7, "four copper and three dielectric layers");
        for (const auto& name : {"F.Cu", "B.Cu"}) {
            bool nonempty = false;
            for (const auto& l : m.layers)
                if (l.name == name)
                    nonempty = !l.polygons.empty();
            check(nonempty, std::string(name) + " polygons > 0");
            area(m,
                 2 * round_area(10, .2) + round_area(10, .4) +
                     (std::string(name) == "F.Cu" ? 2 : 1) * pi / 4,
                 name);
        }
        for (const auto& u : m.report.unsupported)
            check(u.element.rfind("LineWidthMissing:", 0) != 0, "no missing-width report");
    });
    run("ipc_via_plating_missing_grouped", [&] {
        auto m = geometry_read(root / "board_kicad10/board.xml");
        check(m.vias.empty() && m.via_fractions.empty(),
              "missing plating contributes no vias or fractions");
        reports(m, {"ViaPlatingMissing:F.Cu:B.Cu:1", "ViaPlatingMissing:F.Cu:In1.Cu:1"}, true);
    });
    run("ipc_via_plating_mixed", [&] {
        auto m = geometry_read(root / "via_plating_mixed.xml");
        check(m.vias.size() == 3, "exactly three plated vias");
        for (const auto& f : m.via_fractions)
            check(f.via_count == 3, "only plated vias contribute fractions");
        reports(m, {"ViaPlatingMissing:F.Cu:B.Cu:2"});
    });
    return failures == 0;
}

int main() {
    std::ostringstream parser_log;
    struct RestoreLog {
        std::streambuf* previous;
        ~RestoreLog() { std::clog.rdbuf(previous); }
    } restore_log{std::clog.rdbuf(parser_log.rdbuf())};
    if (!golden_regression())
        return 11;
    std::cout << "PASS ipc_linedesc_ref_unchanged\n";
    namespace ecad = chipcae::geometry::ecad;
    const auto root =
        std::filesystem::path(CHIPCAE_TEST_SOURCE_DIR) / "tests/integration/ecad/data";
    auto a = ecad::read_ipc2581(root / "board_2layer.xml");
    if (!a || a.model.layers.size() != 3 || a.model.outline.points.size() != 4)
        return 1;
    const double expected[] = {35e-6, 1.6e-3, 35e-6};
    for (std::size_t i = 0; i < 3; ++i)
        if (std::abs(a.model.layers[i].thickness_m - expected[i]) > 1e-15)
            return 2;
    if (a.model.layers[0].polygons.size() != 1 || a.model.layers[2].polygons.size() != 1)
        return 6;
    auto area = [](const ecad::Polygon& p, double dbu) {
        long double sum = 0;
        for (std::size_t i = 0; i < p.points.size(); ++i) {
            auto a = p.points[i], b = p.points[(i + 1) % p.points.size()];
            sum += static_cast<long double>(a[0]) * b[1] - static_cast<long double>(b[0]) * a[1];
        }
        return std::abs(static_cast<double>(sum)) * dbu * dbu / 2;
    };
    if (std::abs(area(a.model.layers[0].polygons[0], a.model.dbu_m) - 6e-6) > 1e-14)
        return 7;
    auto u = ecad::read_ipc2581(root / "unsupported.xml");
    if (!u || u.model.report.unsupported.size() != 3)
        return 3;
    auto b = ecad::read_ipc2581(root / "board_4layer.xml");
    if (!b || b.model.layers.size() != 5 || b.model.layers[0].polygons.empty())
        return 4;
    const auto trace_area = area(b.model.layers[0].polygons.front(), b.model.dbu_m);
    const double analytic_trace_area = (3.0 * 0.1 + std::acos(-1.0) * 0.05 * 0.05) * 1e-6;
    if (std::abs(trace_area - analytic_trace_area) / analytic_trace_area > 1e-4)
        return 10;
    int four_layer_failures = 0;
    auto check_four_layer = [&](bool ok, const std::string& detail) {
        if (!ok) {
            ++four_layer_failures;
            std::cerr << "FAIL board_4layer: " << detail << '\n';
        }
    };
    const char* layer_names[] = {"F.Cu", "In1.Cu", "Core", "In2.Cu", "B.Cu"};
    const bool copper_flags[] = {true, true, false, true, true};
    const double thicknesses[] = {35e-6, 18e-6, 200e-6, 18e-6, 35e-6};
    const std::vector<std::array<std::int64_t, 2>> outline_points = {
        {0, 0}, {5000, 0}, {5000, 5000}, {0, 5000}};
    check_four_layer(b.model.outline.points == outline_points, "outline vertices unchanged");
    const double outline_area = area(b.model.outline, b.model.dbu_m);
    check_four_layer(std::isfinite(outline_area) && std::abs(outline_area - 25e-6) <= 1e-12,
                     "outline area equals 25e-6 m^2 (absolute tolerance 1e-12 m^2)");
    std::array<double, 5> layer_areas{};
    for (std::size_t i = 0; i < b.model.layers.size(); ++i) {
        const auto& layer = b.model.layers[i];
        const std::string name = layer_names[i];
        check_four_layer(layer.name == name, "layer " + std::to_string(i) + " name is " + name);
        check_four_layer(layer.copper == copper_flags[i], name + " copper flag");
        check_four_layer(std::abs(layer.thickness_m - thicknesses[i]) <= 1e-15,
                         name + " thickness (absolute tolerance 1e-15 m)");
        if (!copper_flags[i]) {
            check_four_layer(layer.polygons.empty(), "Core has no polygons");
            continue;
        }
        for (const auto& polygon : layer.polygons) {
            layer_areas[i] += area(polygon, b.model.dbu_m);
            for (const auto& point : polygon.points)
                check_four_layer(point[0] > 0 && point[0] < 5000 && point[1] > 0 && point[1] < 5000,
                                 name + " vertex strictly inside outline");
        }
        const double fraction = layer_areas[i] / outline_area;
        check_four_layer(std::isfinite(layer_areas[i]) && std::isfinite(fraction) && fraction > 0 &&
                             fraction <= 1,
                         name + " finite copper area / outline area in (0, 1]");
    }
    const struct {
        std::size_t layer;
        double area_m2;
        std::vector<std::array<std::int64_t, 2>> points;
    } rectangles[] = {{1, 2.25e-6, {{500, 500}, {2000, 500}, {2000, 2000}, {500, 2000}}},
                      {3, 3e-6, {{2500, 500}, {4500, 500}, {4500, 2000}, {2500, 2000}}},
                      {4, 7e-6, {{500, 2500}, {4000, 2500}, {4000, 4500}, {500, 4500}}}};
    for (const auto& rectangle : rectangles) {
        const auto& layer = b.model.layers[rectangle.layer];
        check_four_layer(layer.polygons.size() == 1,
                         layer.name + " has exactly one rectangle; actual polygons=" +
                             std::to_string(layer.polygons.size()));
        if (layer.polygons.size() == 1)
            check_four_layer(layer.polygons.front().points == rectangle.points,
                             layer.name + " has four exact vertices in counterclockwise order");
        std::ostringstream detail;
        detail << layer.name << " area expected=" << rectangle.area_m2
               << " actual=" << layer_areas[rectangle.layer]
               << " m^2 (absolute tolerance 1e-12 m^2)";
        check_four_layer(std::abs(layer_areas[rectangle.layer] - rectangle.area_m2) <= 1e-12,
                         detail.str());
    }
    if (four_layer_failures != 0)
        return 14;
    auto c = ecad::read_ipc2581(root / "board_arc.xml");
    if (!c || c.model.layers.size() != 1 || c.model.layers[0].polygons.empty())
        return 5;
    const ScopedMap output_directory;
    const auto output = output_directory.directory;
    std::filesystem::create_directories(output);
    std::string error;
    if (!ecad::apply_material_map(a.model,
                                  std::filesystem::path(CHIPCAE_TEST_SOURCE_DIR) /
                                      "tests/integration/import_cli/material_map.json",
                                  &error))
        return 15;
    if (!ecad::to_stack(a.model, output / "board.stack.json", output / "board.polyset", &error))
        return 8;
    if (!std::filesystem::exists(output / "board.stack.json") ||
        std::filesystem::file_size(output / "board.polyset") == 0)
        return 9;
    std::filesystem::remove_all(output);
    if (!kicad_acceptance())
        return 12;
    if (!geometry_acceptance())
        return 13;
    if (!parser_log.str().empty()) {
        std::cerr << "parser wrote process-global diagnostics: " << parser_log.str();
        return 16;
    }
    std::cout << "IPC-2581 SAX reader checks passed\n";
    return 0;
}
