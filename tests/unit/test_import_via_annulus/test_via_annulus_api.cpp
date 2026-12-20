#include "chipcae/geometry/ecad/ipc2581.hpp"
#include "chipcae/mesh/background/copper_map.hpp"
#if __has_include("via_rings.hpp")
#include "via_rings.hpp"
#define HAS_VIA_RINGS 1
#endif
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace ecad = chipcae::geometry::ecad;
void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
void write(const std::string& text) {
    std::ofstream("api-map.json") << text;
}
const std::string base =
    R"("copper":"copper","FR4":"fr4_eq","fr4_eq":"fr4_eq","layer:F.Cu":"copper","layer:B.Cu":"copper","layer:DIELECTRIC_1":"fr4_eq")";
std::vector<std::string> diagnostics(const ecad::EcadModel& model) {
    std::vector<std::string> result;
    for (const auto& entry : model.report.unsupported)
        result.push_back(entry.element);
    return result;
}
void fractions(const ecad::EcadModel& imported) {
    // Nonoverlapping fixture holes have an analytic sum of annular conductor areas.
    const double pi = std::acos(-1.0);
    const double file_area = 3 * pi * (2.5e-4 * 2.5e-4 - 2.3e-4 * 2.3e-4);
    const double pair_area = pi * (2.5e-4 * 2.5e-4 - 2.25e-4 * 2.25e-4);
    const double global_area = pi * (2.5e-4 * 2.5e-4 - 2.4e-4 * 2.4e-4);
    for (const bool all_pending : {false, true}) {
        auto model = imported;
        if (all_pending) {
            model.vias.clear();
            model.via_fractions.clear();
        }
        model.vias_missing_plating[1].start_layer = "B.Cu";
        model.vias_missing_plating[1].end_layer = "F.Cu";
        auto check = [&](std::size_t count, double area, bool complete) {
            require(model.via_fractions.size() == 1,
                    "mapped vias must initialize one fraction cell per crossed dielectric");
            const auto& cell = model.via_fractions.front();
            require(cell.layer == 1 && cell.via_count == count,
                    "fraction cell must include every restored via on its dielectric");
            const std::array<double, 2> lower = {-2.5e-4, all_pending ? 3.75e-3 : 7.5e-4};
            const std::array<double, 2> upper = {
                all_pending ? (complete ? 2.25e-3 : 2.5e-4) : 4.25e-3, 4.25e-3};
            for (std::size_t axis = 0; axis < 2; ++axis)
                require(std::abs(cell.lower[axis] * model.dbu_m - lower[axis]) < 1e-10 &&
                            std::abs(cell.upper[axis] * model.dbu_m - upper[axis]) < 1e-10,
                        "fraction bounds must expand to contain restored vias");
            const double expected = area / ((upper[0] - lower[0]) * (upper[1] - lower[1]));
            // Absolute 1e-10 plus relative 5.5e-6 tolerance includes circle rasterization error.
            require(std::abs(cell.fraction - expected) <= 1e-10 + 5.5e-6 * expected,
                    "mapped fraction must match the analytic annular conductor area");
        };
        write(
            "{" + base +
            R"(,"via_plating_thickness_m@F.Cu|B.Cu":0.000025,"via_plating_thickness_source":"API fixture"})");
        std::string error;
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        check(all_pending ? 1 : 4, (all_pending ? 0 : file_area) + pair_area, false);
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        check(all_pending ? 1 : 4, (all_pending ? 0 : file_area) + pair_area, false);
        write(
            "{" + base +
            R"(,"via_plating_thickness_m":0.00001,"via_plating_thickness_source":"API fixture"})");
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        check(all_pending ? 2 : 5, (all_pending ? 0 : file_area) + pair_area + global_area, true);
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        check(all_pending ? 2 : 5, (all_pending ? 0 : file_area) + pair_area + global_area, true);
    }
}
void same_layer(const std::filesystem::path& input) {
    std::ifstream source(input);
    const std::string original((std::istreambuf_iterator<char>(source)), {});
    const std::string span = R"(<Span fromLayer="F.Cu" toLayer="B.Cu"/>)";
    for (const std::string layer : {"F.Cu", "B.Cu"}) {
        auto text = original;
        const auto replacement = "<Span fromLayer=\"" + layer + "\" toLayer=\"" + layer + "\"/>";
        std::size_t position = 0, replaced = 0;
        while ((position = text.find(span, position)) != std::string::npos) {
            text.replace(position, span.size(), replacement);
            position += replacement.size();
            ++replaced;
        }
        require(replaced == 2, "same-layer fixture must cover file and missing plating");
        std::ofstream("api-same-layer.xml") << text;
        auto imported = ecad::read_ipc2581("api-same-layer.xml");
        require(static_cast<bool>(imported), imported.error.c_str());
        auto& model = imported.model;
        require(model.vias.size() == 3 && model.vias_missing_plating.size() == 2 &&
                    model.via_fractions.empty(),
                "same-layer spans must preserve file and pending vias without fractions");
        const std::vector<std::string> expected = {"ViaPlatingMissing:" + layer + ":" + layer +
                                                   ":2"};
        require(diagnostics(model) == expected, "missing same-layer plating diagnostic");
        write(
            "{" + base +
            R"(,"via_plating_thickness_m":0.00002,"via_plating_thickness_source":"API fixture"})");
        std::string error;
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        require(model.vias.size() == 5 && model.vias_missing_plating.empty() &&
                    model.via_fractions.empty() && diagnostics(model).empty(),
                "mapping must resolve same-layer plating without creating fractions");
        for (const auto& rings : ecad::detail::build_via_rings(model))
            require(rings.count == 0 && rings.polygons.empty(),
                    "same-layer vias must not generate rings");
    }
}
void priority(const ecad::EcadModel& imported) {
    // A matching pair must override global, and a diameter key must override the pair.
    for (const bool diameter_specific : {false, true}) {
        auto model = imported;
        require(model.vias.size() == 3 && model.vias_missing_plating.size() == 2,
                "priority fixture must contain file and pending vias");
        model.vias_missing_plating[1].start_layer = "B.Cu";
        model.vias_missing_plating[1].end_layer = "F.Cu";
        ecad::UnsupportedElement other{};
        other.element = "preserve:unrelated";
        model.report.unsupported.insert(model.report.unsupported.begin(), other);
        const std::string diameter_key =
            diameter_specific ? R"(,"via_plating_thickness_m@F.Cu|B.Cu#0.0005":0.00003)" : "";
        write("{" + base +
              R"(,"via_plating_thickness_m":0.00001,"via_plating_thickness_m@F.Cu|B.Cu":0.000025)" +
              diameter_key + R"(,"via_plating_thickness_source":"API fixture"})");
        std::string error;
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        require(model.vias.size() == 5 && model.vias_missing_plating.empty(),
                "competing maps must replenish every pending via exactly once");
        require(
            diagnostics(model) == std::vector<std::string>{"preserve:unrelated"},
            "priority mapping must remove missing summaries and preserve unrelated diagnostics");
        const std::array<double, 5> thickness = {
            2e-5, 2e-5, 2e-5, diameter_specific ? 3e-5 : 2.5e-5, 1e-5};
        const std::array<double, 5> inner_radius = {
            2.3e-4, 2.3e-4, 2.3e-4, diameter_specific ? 2.2e-4 : 2.25e-4, 2.4e-4};
        // Absolute 1e-10 m plus relative 5.5e-6 tolerance for physical quantities.
        auto close = [](double actual, double expected) {
            return std::abs(actual - expected) <= 1e-10 + 5.5e-6 * std::abs(expected);
        };
        for (std::size_t i = 0; i < model.vias.size(); ++i) {
            const auto& via = model.vias[i];
            require(via.id == "#" + std::to_string(i) && via.parse_index == i,
                    "priority mapping must preserve source IDs and order");
            require(via.plating_source == (i < 3 ? "file" : "map"),
                    "file plating must take priority over every mapping");
            require(via.plating_reference == (i < 3 ? "file:plating" : "map:API fixture"),
                    "priority mapping must preserve the selected plating reference");
            require(close(via.plating_thickness_m, thickness[i]),
                    "each via must retain its highest-priority plating thickness");
            require(close(via.outer_radius_dbu * model.dbu_m, 2.5e-4) &&
                        close(via.inner_radius_dbu * model.dbu_m, inner_radius[i]),
                    "via radii must reflect the selected plating thickness");
            require(via.start_layer == (i == 4 ? "B.Cu" : "F.Cu") &&
                        via.end_layer == (i == 4 ? "F.Cu" : "B.Cu") &&
                        via.dielectric_layers == std::vector<std::size_t>{1},
                    "priority mapping must preserve directed spans and crossed dielectrics");
        }
    }
}
template <class Model>
void state(Model model) {
    if constexpr (requires {
                      model.vias_missing_plating;
                      model.vias[0].parse_index;
                  }) {
        require(model.vias.size() == 3 && model.vias_missing_plating.size() == 2,
                "reader must retain pending vias separately");
        require(model.vias[0].id == "#0" && model.vias_missing_plating[0].id == "#3",
                "reader normalizes IDs at source encounter");
        require(model.vias[2].parse_index == 2 && model.vias_missing_plating[1].parse_index == 4,
                "source encounter order spans both collections");
        auto before = diagnostics(model);
        write("{" + base + "}");
        std::string error;
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        require(model.vias_missing_plating.size() == 2 && diagnostics(model) == before,
                "no mapping must preserve missing diagnostics");
        require(ecad::to_stack(model, "api-stack.json", "api-polyset.json", &error), error.c_str());
        require(model.vias_missing_plating.size() == 2 && diagnostics(model) == before,
                "to_stack must leave pending and diagnostics unchanged");
        // Give the second pending hole a different directed pair: only one is replenished.
        model.vias_missing_plating[1].start_layer = "B.Cu";
        model.vias_missing_plating[1].end_layer = "F.Cu";
        ecad::UnsupportedElement other{};
        other.element = "preserve:unrelated";
        model.report.unsupported.insert(model.report.unsupported.begin(), other);
        write(
            "{" + base +
            R"(,"via_plating_thickness_m@F.Cu|B.Cu":0.000025,"via_plating_thickness_source":"API fixture"})");
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        require(model.vias.size() == 4 && model.vias_missing_plating.size() == 1,
                "pair map must replenish only matching pending holes");
        require(model.vias.back().id == "#3" && model.vias.back().parse_index == 3,
                "replenishment must preserve source ID and order");
        require(diagnostics(model) ==
                    std::vector<std::string>{"preserve:unrelated", "ViaPlatingMissing:B.Cu:F.Cu:1"},
                "partial replenishment must rebuild only missing summaries");
        auto once = diagnostics(model);
        require(ecad::apply_material_map(model, "api-map.json", nullptr), "repeat pair map");
        require(model.vias.size() == 4 && diagnostics(model) == once, "mapping must be idempotent");
        write(
            "{" + base +
            R"(,"via_plating_thickness_m":0.00002,"via_plating_thickness_source":"API fixture"})");
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        require(model.vias.size() == 5 && model.vias_missing_plating.empty(),
                "global map replenishes remainder");
        require(diagnostics(model) == std::vector<std::string>{"preserve:unrelated"},
                "fully replenished diagnostics");
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        require(model.vias.size() == 5 && model.vias_missing_plating.empty(), "repeat global map");

        // Each source has two distinct references in reverse order, with a repeated file spec.
        model.vias[0].plating_reference = "file:z";
        model.vias[3].plating_reference = "map:z";
        const auto rings = ecad::detail::build_via_rings(model);
        const std::vector<std::string> expected = {
            "file:plating", "file:z", "map:API fixture", "map:z"};
        require(rings[1].references == expected,
                "layer references must be unique and sorted within each source, file first");
    } else {
        require(false, "pending via state and source indices are missing");
    }
}
struct CommaDecimal : std::numpunct<char> {
    char do_decimal_point() const override { return ','; }
};
template <class Model>
void boundaries(Model model) {
    if constexpr (requires { model.vias_missing_plating; }) {
        const auto previous_locale = std::locale();
        std::locale::global(std::locale(previous_locale, new CommaDecimal));
        model.vias.clear();
        model.vias_missing_plating.resize(1);
        auto& pending = model.vias_missing_plating[0];
        model.dbu_m = 1.0 / 1024;
        pending.diameter_dbu = 64; // D=1/16, endpoints exactly representable.
        const double lower = 1.0 / 16 - 1.0 / 2048, upper = 1.0 / 16 + 1.0 / 2048;
        for (double value : {lower, upper, std::nextafter(lower, 0.), std::nextafter(upper, 1.)}) {
            auto copy = model;
            std::ostringstream key;
            key.imbue(std::locale::classic());
            key << std::setprecision(17) << value;
            write("{" + base + ",\"via_plating_thickness_m@F.Cu|B.Cu#" + key.str() +
                  R"(":0.00002,"via_plating_thickness_source":"API fixture"})");
            std::string error;
            const bool accepted = ecad::apply_material_map(copy, "api-map.json", &error);
            const bool endpoint = value >= lower && value <= upper;
            require(accepted == endpoint,
                    "half-DBU interval endpoints and adjacent binary64 values");
            require(endpoint ? copy.vias.size() == 1 : error.starts_with("invalid material map:"),
                    "boundary result");
        }
        // The accepted 493um hole retains the unquantized 0.55um inner radius.
        model.dbu_m = 1e-6;
        pending.diameter_dbu = 493;
        write(
            "{" + base +
            R"(,"via_plating_thickness_m@F.Cu|B.Cu":0.00024595,"via_plating_thickness_source":"API fixture"})");
        std::string error;
        require(ecad::apply_material_map(model, "api-map.json", &error), error.c_str());
        require(std::abs(model.vias[0].inner_radius_dbu * model.dbu_m - 5.5e-7) <= 5.5e-11,
                "493um hole must retain 0.55um inner radius");
        std::locale::global(previous_locale);
    } else {
        require(false, "pending via boundary API missing");
    }
}
int main() {
    try {
        const auto input = std::filesystem::path(CHIPCAE_SOURCE_DIR) /
                           "tests/integration/ecad/data/kicad_like/via_plating_mixed.xml";
        auto imported = ecad::read_ipc2581(input);
        require(static_cast<bool>(imported), imported.error.c_str());
        fractions(imported.model);
        same_layer(input);
        priority(imported.model);
        state(imported.model);
        boundaries(imported.model);
#ifdef HAS_VIA_RINGS
        ecad::Polygon outer, hole;
        outer.points = {{{0, 0}}, {{10, 0}}, {{10, 10}}, {{0, 10}}};
        hole.points = {{{2, 2}}, {{8, 2}}, {{8, 8}}, {{2, 8}}}; // deliberately wrong winding
        auto paths = [&](const ecad::Polygon& inner) {
            std::vector<chipcae::mesh::CopperPath> result;
            for (const auto* polygon : std::array<const ecad::Polygon*, 2>{&outer, &inner}) {
                result.emplace_back();
                for (const auto& p : polygon->points)
                    result.back().push_back({p[0] * 1e-4, p[1] * 1e-4});
            }
            return result;
        };
        const auto wrong = chipcae::mesh::rasterize_copper({0, .001}, {0, .001}, paths(hole))[0];
        ecad::detail::normalize_via_ring(hole, true);
        require(hole.points[1][1] > hole.points[2][1] || hole.points[1][0] > hole.points[2][0],
                "hole reversed");
        const auto corrected =
            chipcae::mesh::rasterize_copper({0, .001}, {0, .001}, paths(hole))[0];
        require(std::abs(corrected - .64) < 1e-10 && std::abs(wrong - 1) < 1e-10,
                "NonZero winding repair must recover hole area");
        auto correct = hole;
        std::reverse(hole.points.begin(), hole.points.end());
        ecad::detail::normalize_via_ring(hole, true);
        require(hole.points == correct.points, "normalization stable after artificial reversal");
        auto mapped = imported.model;
        write("{" + base + "}");
        std::string error;
        require(ecad::apply_material_map(mapped, "api-map.json", &error), error.c_str());
        const auto generated = ecad::detail::build_via_rings(mapped);
        outer = generated[1].polygons[0];
        hole = generated[1].polygons[1];
        // Reuse paths at 0.1um instead of the square example's scale.
        auto circular_paths = [&] {
            auto result = paths(hole);
            for (auto& ring : result)
                for (auto& p : ring)
                    for (auto& coordinate : p)
                        coordinate *= .001;
            return result;
        };
        const auto original =
            chipcae::mesh::rasterize_copper({-.001, .001}, {0, .002}, circular_paths())[0];
        std::reverse(hole.points.begin(), hole.points.end());
        const auto filled =
            chipcae::mesh::rasterize_copper({-.001, .001}, {0, .002}, circular_paths())[0];
        long double hole_area = 0;
        for (std::size_t i = 0; i < hole.points.size(); ++i) {
            const auto& a = hole.points[i];
            const auto& b = hole.points[(i + 1) % hole.points.size()];
            hole_area +=
                static_cast<long double>(a[0]) * b[1] - static_cast<long double>(b[0]) * a[1];
        }
        require(hole_area > 0, "artificially reversed generated hole must be positive");
        require(std::abs((filled - original) - static_cast<double>(hole_area) * .5e-14 / 4e-6) <
                    1e-10,
                "wrong generated winding fills the entire hole");
        ecad::detail::normalize_via_ring(hole, true);
        const auto repaired =
            chipcae::mesh::rasterize_copper({-.001, .001}, {0, .002}, circular_paths())[0];
        require(std::abs(repaired - original) < 1e-10,
                "normalization restores generated annulus raster area");

        mapped.vias.front().position[0] = std::numeric_limits<std::int64_t>::max();
        require(!ecad::to_stack(mapped, "invalid-stack.json", "invalid-polyset.json", &error) &&
                    error == "via center exceeds representable polyset range",
                "to_stack must return the via geometry error");
        require(!ecad::to_stack(mapped, "invalid-stack.json", "invalid-polyset.json"),
                "to_stack must reject invalid via geometry without an error sink");
        require(!std::filesystem::exists("invalid-stack.json") &&
                    !std::filesystem::exists("invalid-polyset.json"),
                "invalid via geometry must not publish stack or polyset");

#else
        require(false, "production ring normalization missing");
#endif
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
