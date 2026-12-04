#define CHIPCAE_ENABLE_ECAD 1
#include "../../../kernel/src/import_ecad_defects.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace ecad = chipcae::geometry::ecad;
namespace geometry = chipcae::geometry;
constexpr auto ignored = "non-physical metadata ignored";
constexpr auto confirm = "confirm omitted metadata, components or text";
using Point = std::pair<const char*, const char*>;
std::string polygon(std::initializer_list<Point> points) {
    std::string xml = "<Polygon>";
    bool first = true;
    for (const auto& [x, y] : points) {
        xml += std::string(first ? "<PolyBegin" : "<PolyStepSegment") + " x=\"" + x + "\" y=\"" +
               y + "\"/>";
        first = false;
    }
    return xml + "</Polygon>";
}
std::string line(const char* x, const char* y, const char* u, const char* v) {
    return std::string("<Line startX=\"") + x + "\" startY=\"" + y + "\" endX=\"" + u +
           "\" endY=\"" + v + "\"/>";
}
const auto rectangle = polygon({{"0", "0"}, {"4", "0"}, {"4", "3"}, {"0", "3"}});
const auto pentagon = polygon({{"0", "0"}, {"4", "0"}, {"4", "2"}, {"2", "3"}, {"0", "2"}});
const auto bottom = line("0", "0", "4", "0");
const auto right = line("4", "0", "4", "3");
const auto top = line("4", "3", "0", "3");
const auto left = line("0", "3", "0", "0");
const auto cycle = bottom + right + top + left;
struct Case {
    std::string name, shape;
    bool equivalent = false;
    std::string profile = rectangle, units = "MILLIMETER";
    bool before_profile = false;
};
std::vector<Case> cases() {
    return {
        // A: equal bounds cannot prove equality of these literal vertex rings.
        {"A1_self_intersection", polygon({{"0", "0"}, {"4", "0"}, {"0", "3"}, {"4", "3"}})},
        {"A2_notch",
         polygon({{"0", "0"},
                  {"4", "0"},
                  {"4", "3"},
                  {"2", "3"},
                  {"2", "1"},
                  {"1", "1"},
                  {"1", "3"},
                  {"0", "3"}})},
        {"A3_two_triangles",
         polygon({{"0", "0"}, {"4", "0"}, {"0", "3"}}) +
             polygon({{"4", "3"}, {"4", "2"}, {"3", "3"}})},
        {"A4_diagonals", line("0", "0", "4", "3") + line("0", "3", "4", "0")},
        {"A5_open_U", bottom + right + left}, // Top edge is missing.
        {"A6_clipped_corner",
         polygon({{"0", "0"}, {"4", "0"}, {"4", "3"}, {"1", "3"}, {"0", "2"}})},
        {"A7_interior_hole", rectangle + polygon({{"1", "1"}, {"2", "1"}, {"2", "2"}, {"1", "2"}})},
        // Non-extreme vertex changes by exactly one micron; bounds stay identical.
        {"A8_millimeter_one_dbu",
         polygon({{"0", "0"}, {"4", "0"}, {"4", "2.001"}, {"2", "3"}, {"0", "2"}}),
         false,
         pentagon},
        {"A9_micron_one_dbu",
         polygon({{"0", "0"}, {"4000", "0"}, {"4000", "2001"}, {"2000", "3000"}, {"0", "2000"}}),
         false,
         polygon({{"0", "0"}, {"4000", "0"}, {"4000", "2000"}, {"2000", "3000"}, {"0", "2000"}}),
         "MICRON"},
        // B: each independent representation describes the same rectangle.
        {"B1_identical", rectangle, true},
        {"B2_rotated_start", polygon({{"4", "3"}, {"0", "3"}, {"0", "0"}, {"4", "0"}}), true},
        {"B3_reversed", polygon({{"0", "0"}, {"0", "3"}, {"4", "3"}, {"4", "0"}}), true},
        {"B4_explicit_closure",
         polygon({{"0", "0"}, {"4", "0"}, {"4", "3"}, {"0", "3"}, {"0", "0"}}),
         true},
        {"B5_collinear_vertex",
         polygon({{"0", "0"}, {"2", "0"}, {"4", "0"}, {"4", "3"}, {"0", "3"}}),
         true},
        {"B6_shuffled_mixed_lines",
         "<UserSpecial>" + top + line("0", "0", "0", "3") + line("4", "3", "4", "0") + bottom +
             "<LineDesc lineWidth=\"0.1\"/></UserSpecial>",
         true},
        {"B7_inch_rectangle", rectangle, true, rectangle, "INCH"},
        // C: additional primitives, rings and graph branches invalidate equivalence.
        {"C1_mixed_polygon_line", rectangle + bottom},
        {"C2_second_exterior_ring",
         rectangle + polygon({{"5", "0"}, {"6", "0"}, {"6", "1"}, {"5", "1"}})},
        {"C3_spike_reversal",
         polygon({{"0", "0"}, {"3", "0"}, {"2", "0"}, {"4", "0"}, {"4", "3"}, {"0", "3"}})},
        {"C4_three_line_open_chain", bottom + right + top},
        {"C5_degree_three_T", cycle + line("4", "0", "2", "1")},
        // Nested Lines are malformed primitives even if their endpoints form a rectangle.
        {"extra_nested_lines",
         "<Line startX=\"0\" startY=\"0\" endX=\"4\" endY=\"0\">" + right + top + left + "</Line>"},
        // Adjacent duplicates and repeated closure are harmless on either side.
        {"extra_adjacent_duplicates",
         polygon({{"0", "0"},
                  {"0", "0"},
                  {"4", "0"},
                  {"4", "0"},
                  {"4", "3"},
                  {"0", "3"},
                  {"0", "0"},
                  {"0", "0"}}),
         true},
        {"extra_profile_normalization",
         rectangle,
         true,
         polygon(
             {{"2", "0"}, {"4", "0"}, {"4", "0"}, {"4", "3"}, {"0", "3"}, {"0", "0"}, {"2", "0"}})},
        // A reversal at the cyclic seam must survive simplification.
        {"extra_seam_spike",
         polygon({{"2", "0"}, {"1", "0"}, {"4", "0"}, {"4", "3"}, {"0", "3"}, {"0", "0"}})},
        {"extra_degenerate_two_vertices", polygon({{"0", "0"}, {"4", "3"}, {"0", "0"}})},
        // Nonadjacent repeated vertex creates an extra excursion, not a simple ring.
        {"extra_repeated_vertex",
         polygon({{"0", "0"}, {"4", "0"}, {"4", "3"}, {"2", "1"}, {"4", "0"}, {"0", "3"}})},
        // All endpoints have degree two, but there are two disconnected cycles.
        {"extra_disconnected_cycles",
         cycle + line("1", "1", "2", "1") + line("2", "1", "2", "2") + line("2", "2", "1", "1")},
        {"extra_zero_length_line", cycle + line("1", "1", "1", "1")},
        {"extra_duplicate_undirected_edge", cycle + line("4", "0", "0", "0")},
        // Location/Point contribute to bounds but cannot prove polygon geometry.
        {"extra_location_contamination", rectangle + "<Location x=\"1\" y=\"1\"/>"},
        {"extra_point_contamination", rectangle + "<Point x=\"1\" y=\"1\"/>"},
        // Profile evidence must itself contain exactly one polygon and no other primitive.
        {"extra_profile_two_rings", rectangle, false, rectangle + rectangle},
        {"extra_profile_mixed_line", rectangle, false, rectangle + bottom},
        {"extra_profile_location", rectangle, false, rectangle + "<Location x=\"1\" y=\"1\"/>"},
        {"extra_profile_point", rectangle, false, rectangle + "<Point x=\"1\" y=\"1\"/>"},
        {"extra_before_profile", rectangle, true, rectangle, "MILLIMETER", true},
    };
}
struct Temporary {
    std::filesystem::path path;
    Temporary() {
        std::random_device random;
        do {
            path = std::filesystem::temp_directory_path() /
                   ("outline-doc-" + std::to_string(random()) + "-" + std::to_string(random()));
        } while (!std::filesystem::create_directory(path));
    }
    ~Temporary() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};
std::string board(const Case& item) {
    const auto profile = "<Profile>" + item.profile + "</Profile>\n";
    const auto features = "<LayerFeature layerRef=\"Doc\"><Set>\n<Features>" + item.shape +
                          "</Features>\n</Set></LayerFeature>\n";
    return "<IPC-2581>\n<CadHeader units=\"" + item.units +
           "\"/>\n<CadData>\n"
           "<Layer name=\"Cu\" layerFunction=\"CONDUCTOR\"/>\n"
           "<Layer name=\"Doc\" layerFunction=\"BOARD_OUTLINE\"/>\n"
           "<Stackup><StackupGroup><StackupLayer layerOrGroupRef=\"Cu\" thickness=\"0.035\" "
           "matDes=\"FR4\"/></StackupGroup></Stackup>\n<Step name=\"outline\">\n" +
           (item.before_profile ? features + profile : profile + features) +
           "</Step></CadData></IPC-2581>\n";
}
int failures = 0;
void check(bool condition, const std::string& message) {
    if (!condition) {
        ++failures;
        std::cerr << "  " << message << '\n';
    }
}
void verify(const Case& item) {
    Temporary tmp;
    const auto xml = board(item);
    const auto file = tmp.path / "board.xml";
    {
        std::ofstream out(file, std::ios::binary);
        out << xml;
        if (!out)
            throw std::runtime_error("cannot write synthetic XML");
    }
    const auto result = ecad::read_ipc2581(file);
    check(static_cast<bool>(result), "parse succeeds: " + result.error);
    if (!result)
        return;
    // Derive identity from the generated source line, never from parser output.
    const auto position = xml.find("<Features>");
    const auto source_line =
        1 + std::count(xml.begin(),
                       xml.begin() + static_cast<std::string::difference_type>(position),
                       '\n');
    const auto id = "board/Features/" + std::to_string(source_line);
    const auto& entries = result.model.report.unsupported;
    check(std::count_if(entries.begin(),
                        entries.end(),
                        [](const auto& entry) { return entry.element == "Features"; }) == 1,
          "exactly one Features diagnostic");
    const auto entry = std::find_if(
        entries.begin(), entries.end(), [](const auto& row) { return row.element == "Features"; });
    if (entry != entries.end()) {
        check(entry->line == static_cast<std::uint64_t>(source_line), "source-derived line");
        check((entry->context == "outline-doc") == item.equivalent,
              "expected context " +
                  std::string(item.equivalent ? "outline-doc" : "not outline-doc") + ", got '" +
                  entry->context + "'");
    }
    const auto defects = chipcae::importer::ecad_defects::board_defects(result.model.report, false);
    for (const bool accept : {true, false}) {
        const auto policy = geometry::apply_repair_policy(defects, {}, accept);
        check(std::count_if(policy.defects.begin(),
                            policy.defects.end(),
                            [&](const auto& defect) {
                                return defect.defect_id.starts_with("board/Features/");
                            }) == 1,
              "exactly one Features defect");
        const auto found = std::find_if(policy.defects.begin(),
                                        policy.defects.end(),
                                        [&](const auto& defect) { return defect.defect_id == id; });
        check(found != policy.defects.end(), "source-derived ID " + id);
        if (found == policy.defects.end())
            continue;
        const auto expected_tier = item.equivalent ? geometry::Tier::A : geometry::Tier::B;
        const auto action = item.equivalent ? ignored : confirm;
        check(found->tier == expected_tier,
              std::string(accept ? "accepted" : "unaccepted") + " expected tier " +
                  (item.equivalent ? "A" : "B") + ", got " + geometry::tier_name(found->tier));
        check(found->suggestion == action,
              "expected suggestion '" + std::string(action) + "', got '" + found->suggestion + "'");
        check(found->action == (item.equivalent || accept ? action : ""),
              "repair action, got '" + found->action + "'");
        check(found->rejection_reason ==
                  (item.equivalent || accept ? "" : "tier B defect requires explicit confirmation"),
              "confirmation guard, got '" + found->rejection_reason + "'");
    }
}
} // namespace
int main() {
    int failed_cases = 0;
    const auto inputs = cases();
    for (const auto& item : inputs) {
        const auto before = failures;
        std::cout << "CASE " << item.name << std::endl;
        try {
            verify(item);
        } catch (const std::exception& error) {
            check(false, error.what());
        }
        const bool failed = before != failures;
        failed_cases += failed ? 1 : 0;
        std::cout << (failed ? "FAIL " : "PASS ") << item.name << std::endl;
    }
    std::cout << "Cases: " << inputs.size() << ", failed: " << failed_cases
              << "; assertion failures: " << failures << '\n';
    return failures ? 1 : 0;
}
