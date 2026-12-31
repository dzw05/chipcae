#include "case_v2.hpp"

#include <algorithm>
#include <cmath>
#include <jsoncons/json.hpp>
#include <jsoncons/json_cursor.hpp>
#include <regex>
#include <set>
#include <stdexcept>

namespace chipcae::screen_compare::v2 {
namespace {
using Json = jsoncons::ojson;
using Names = std::set<std::string>;
void require(bool ok, const char* reason) {
    if (!ok)
        throw std::invalid_argument(reason);
}
void keys(const Json& j, const Names& names) {
    require(j.is_object(), "OBJECT_REQUIRED");
    for (const auto& member : j.object_range())
        require(names.contains(member.key()), "UNKNOWN_FIELD");
    for (const auto& name : names)
        require(j.contains(name), "FIELD_MISSING");
}
std::string text(const Json& j) {
    require(j.is_string() && !j.as_string_view().empty(), "expected nonempty string");
    return j.as<std::string>();
}
double number(const Json& j) {
    require(j.is_number(), "expected SI number");
    const double value = j.as<double>();
    require(std::isfinite(value), "NONFINITE");
    return value;
}
auto array(const Json& j) {
    require(j.is_array(), "expected array");
    return j.array_range();
}
std::array<double, 4> rect(const Json& j) {
    require(j.is_array() && j.size() == 4, "rectangle requires four coordinates");
    std::array<double, 4> result;
    for (std::size_t i = 0; i < 4; ++i)
        result[i] = number(j.at(i));
    require(result[0] < result[2] && result[1] < result[3], "nonpositive rectangle extent");
    return result;
}
} // namespace
Case parse(std::string_view raw) {
    require(raw.size() <= 1024 * 1024, "RAW_JSON_GATE");
    // Match JSON strings first so diagnostic words inside IDs remain ordinary text.
    const std::regex tokens(R"re("(?:[^"\\]|\\.)*"|(-?Infinity|NaN))re");
    const std::string input(raw);
    for (std::sregex_iterator it(input.begin(), input.end(), tokens), last; it != last; ++it)
        require(!(*it)[1].matched, "NONFINITE");
    jsoncons::json_options options;
    options.allow_comments(false).max_nesting_depth(32);
    std::vector<Names> stack;
    using Event = jsoncons::staj_event_type;
    for (jsoncons::json_string_cursor cur(raw, options, jsoncons::strict_json_parsing{});
         !cur.done();
         cur.next()) {
        const auto& e = cur.current();
        if (e.event_type() == Event::begin_object)
            stack.emplace_back();
        if (e.event_type() == Event::key)
            require(stack.back().insert(e.get<std::string>()).second, "DUPLICATE_KEY");
        if (e.event_type() == Event::end_object)
            stack.pop_back();
    }
    const auto j = Json::parse(raw, options);
    require(j.contains("schema") && text(j.at("schema")) == "chipcae.screen-case/2", "SCHEMA");
    require(j.contains("units"), "UNITS_MISSING");
    keys(j,
         {"schema",
          "units",
          "footprint_m",
          "z_m",
          "materials",
          "layers",
          "boundaries",
          "surface_sources"});
    require(text(j.at("schema")) == "chipcae.screen-case/2", "SCHEMA");
    require(text(j.at("units")) == "SI", "explicit SI units required");
    Case result;
    result.footprint = rect(j.at("footprint_m"));
    for (const auto& z : array(j.at("z_m"))) {
        double value = number(z);
        require(result.z.empty() || result.z.back() < value, "Z_NONMONOTONE");
        result.z.push_back(value);
    }
    require(result.z.size() >= 2, "z axis requires at least one segment");
    Names materials, layers, sources;
    for (const auto& m : array(j.at("materials"))) {
        keys(m, {"id", "k_W_mK"});
        Material material{text(m.at("id")), number(m.at("k_W_mK"))};
        require(materials.insert(material.id).second, "duplicate material id");
        require(material.conductivity > 0, "conductivity must be positive");
        result.materials.push_back(material);
    }
    double end = result.z.front();
    for (const auto& l : array(j.at("layers"))) {
        keys(l, {"id", "zmin_m", "zmax_m", "material_id"});
        Layer layer{text(l.at("id")),
                    text(l.at("material_id")),
                    number(l.at("zmin_m")),
                    number(l.at("zmax_m"))};
        require(layers.insert(layer.id).second, "duplicate layer id");
        require(materials.contains(layer.material_id), "unknown layer material");
        require(layer.zmin < layer.zmax, "THICKNESS_NONPOSITIVE");
        // Exact membership is intentional: no snapping of thin SI interfaces.
        require(std::binary_search(result.z.begin(), result.z.end(), layer.zmin) &&
                    std::binary_search(result.z.begin(), result.z.end(), layer.zmax),
                "INTERFACE_OFF_AXIS");
        require(!(layer.zmin < end) && !(end < layer.zmin), "OVERLAP");
        end = layer.zmax;
        result.layers.push_back(layer);
    }
    require(!(end < result.z.back()) && !(result.z.back() < end), "layers must cover z axis");
    const auto& bc = j.at("boundaries");
    require(bc.is_object(), "OBJECT_REQUIRED");
    for (const auto* face : {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"})
        require(bc.contains(face), "FACE_MISSING");
    keys(bc, {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"});
    std::size_t index = 0;
    for (const auto* face : {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"}) {
        const auto& b = bc.at(face);
        require(b.is_object() && b.contains("kind"), "boundary kind required");
        const auto kind = text(b.at("kind"));
        auto& out = result.boundaries[index++];
        if (kind == "adiabatic") {
            keys(b, {"kind"});
            out.kind = Boundary::Kind::adiabatic;
        } else if (kind == "temperature") {
            keys(b, {"kind", "temperature_K"});
            out.kind = Boundary::Kind::temperature;
            out.temperature_K = number(b.at("temperature_K"));
            require(out.temperature_K > 0, "temperature must be positive Kelvin");
        } else {
            require(kind == "convection", "unknown boundary kind");
            keys(b, {"kind", "ambient_K", "h_W_m2K"});
            out.kind = Boundary::Kind::convection;
            out.temperature_K = number(b.at("ambient_K"));
            out.h_W_m2K = number(b.at("h_W_m2K"));
            require(out.temperature_K > 0 && out.h_W_m2K > 0, "invalid convection parameters");
        }
    }
    for (const auto& s : array(j.at("surface_sources"))) {
        keys(s, {"id", "rect_m", "z_m", "power_W"});
        SurfaceSource source{
            text(s.at("id")), rect(s.at("rect_m")), number(s.at("z_m")), number(s.at("power_W"))};
        require(sources.insert(source.id).second, "duplicate source id");
        for (std::size_t d = 0; d < 2; ++d)
            require(result.footprint[d] <= source.rect[d] &&
                        source.rect[d + 2] <= result.footprint[d + 2],
                    "OUT_OF_BOUNDS");
        require(std::binary_search(result.z.begin(), result.z.end(), source.z),
                "surface source off explicit z axis");
        require(source.power_W >= 0, "negative source power");
        result.surface_sources.push_back(source);
    }
    return result;
}
} // namespace chipcae::screen_compare::v2
