#include "ipc2581_stream.hpp"
#include "soldermask_opening_internal.hpp"
#include "via_rings.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <clipper2/clipper.h>
#include <cmath>
#include <expat.h>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <sstream>
#include <string_view>

namespace chipcae::geometry::ecad {
std::vector<Polygon> detail::polygons_from_paths(const Clipper2Lib::Paths64& paths) {
    std::vector<Polygon> polygons;
    for (const auto& path : paths) {
        if (path.size() < 3 || std::abs(Clipper2Lib::Area(path)) < 1)
            continue;
        Polygon polygon;
        for (const auto& p : path)
            polygon.points.push_back({p.x, p.y});
        polygons.push_back(std::move(polygon));
    }
    return polygons;
}
namespace {
// Context is internal evidence, never part of a report ID or serialized output.
constexpr const char *kNetlist = "netlist", *kContent = "content", *kBom = "bom",
                     *kHeader = "header", *kStepAttr = "step-attr", *kDatum = "datum",
                     *kElectrical = "spec-electrical", *kSpecText = "spec-text",
                     *kDocLayer = "doc-layer", *kOutlineDoc = "outline-doc",
                     *kEmptyDict = "empty-dict", *kInstanced = "def-instanced";
struct Parser {
    EcadModel model;
    detail::ViaFractionPolicy via_fraction_policy = detail::ViaFractionPolicy::FullModel;
    detail::SoldermaskOpeningContext* opening_context = nullptr;
    Polygon opening_profile;
    struct HoleDef {
        double diameter = 0;
        bool plated = false;
    };
    std::map<std::string, HoleDef> holes;
    std::map<std::string, Component> packages;
    using SourcePoint = std::array<double, 2>;
    std::map<std::string, std::vector<SourcePoint>> package_points, package_pins;
    std::vector<SourcePoint> component_origins;
    struct ComponentPlacement {
        unsigned locations = 0, transforms = 0;
        bool valid = true;
    };
    std::vector<ComponentPlacement> component_placements;
    SourcePoint source_point(const XML_Char** a) const {
        return {number(attr(a, "x")) * scale(), number(attr(a, "y")) * scale()};
    }
    std::map<std::string, std::pair<std::string, std::string>> spans;
    std::map<std::string, std::string> layer_specs;
    std::map<std::string, double> plating;
    std::map<std::string, double> plating_m;
    std::string definition_layer, package, padstack, spec;
    struct Pending {
        Via via;
        SourcePoint source_center_m{};
        std::string layer, spec, source_geometry;
        double diameter = 0, rotation = 0;
        bool oval_transform_supported = true;
        bool plated = true, artwork = false, mirror = false;
        std::string component_ref, pin_ref, net;
        std::vector<std::size_t> pin_slots;
        unsigned locations = 0;
        bool location_valid = true;
        std::size_t pin_refs = 0;
    };
    struct SideView {
        std::size_t slot, depth;
        std::string owner, line;
        std::vector<SourcePoint> points;
        unsigned outlines = 0, polygons = 0, descriptions = 0;
        bool valid = true;
    };
    std::vector<SideView> side_views;
    std::size_t side_depth = 0;
    std::vector<Pending> pending;
    std::string set_net, set_geometry;
    std::set<std::size_t> proven_pin_geometry, paired_pads;
    struct PadDefinitionGeometry {
        std::string owner, layer, primitive;
        Pending local;
        std::size_t slot, primitive_slot = std::numeric_limits<std::size_t>::max();
        bool user = false, valid = true, pin_definition = false;
        std::string pin_name;
        unsigned references = 0;
        bool catalog_valid = true;
        unsigned locations = 0, transforms = 0;
    };
    std::vector<PadDefinitionGeometry> pad_geometry_definitions;
    std::size_t pad_geometry_depth = 0, pin_geometry_depth = 0;
    std::size_t pin_geometry_index = 0;
    std::map<std::size_t, std::vector<Polygon>> pad_geometry;
    void emit_pad_geometry(std::size_t index, Polygon polygon, double circle_radius_m = 0) {
        const auto& p = pending[index];
        model.pad_copper_sources.push_back({p.via.padstack,
                                            p.net,
                                            p.layer,
                                            p.via.position,
                                            polygon,
                                            p.via.source_line,
                                            circle_radius_m});
        pad_geometry[index].push_back(polygon);
        model.layers[layer_index.at(pending[index].layer)].polygons.push_back(std::move(polygon));
    }

    bool in_hole = false, in_pad = false, in_component = false;
    double scale() const { return units_to_m / model.dbu_m; }
    static std::string value(const XML_Char** a, const char* key) {
        auto v = attr(a, key);
        return v ? v : "";
    }
    std::array<std::int64_t, 2> point(const XML_Char** a) const {
        return {std::llround(number(attr(a, "x")) * scale()),
                std::llround(number(attr(a, "y")) * scale())};
    }
    std::map<std::size_t, std::string> stack_specs;
    std::map<std::size_t, std::uint64_t> explicit_zero_thickness;
    std::map<std::string, std::size_t> stack_layer_counts;
    std::set<std::size_t> explicit_materials;
    std::map<std::string, std::string> materials;
    std::size_t material_general_depth = 0;
    enum class Kind { copper, dielectric, skipped, mask, unknown };
    static std::string uppercase(std::string s) {
        for (char& c : s)
            if (c >= 'a' && c <= 'z')
                c -= 'a' - 'A';
        return s;
    }
    static Kind classify(const std::string& raw) {
        const auto f = uppercase(raw);
        if (f == "SOLDERMASK")
            return Kind::mask;
        for (const auto* name : {"SILKSCREEN",
                                 "LEGEND",
                                 "SOLDERPASTE",
                                 "PASTEMASK",
                                 "DOCUMENT",
                                 "ASSEMBLY",
                                 "COURTYARD",
                                 "GLUE",
                                 "BOARD_OUTLINE"})
            if (f == name)
                return Kind::skipped;
        if (f.rfind("DRILL", 0) == 0)
            return Kind::skipped;
        for (const auto* name : {"CONDUCTOR", "SIGNAL", "PLANE", "MIXED"})
            if (f.find(name) != std::string::npos)
                return Kind::copper;
        return f.rfind("DIEL", 0) == 0 ? Kind::dielectric : Kind::unknown;
    }
    bool skipped(const std::string& name) const {
        const auto it = layer_defs.find(name);
        if (it == layer_defs.end())
            return false;
        const auto k = classify(it->second.first);
        return k != Kind::copper && k != Kind::dielectric;
    }
    // All keys use the same source diameter * units_to_m / 2 / fine DBU conversion.
    std::map<double, Polygon> opening_templates;
    static Polygon circle_polygon(SourcePoint center, double radius, bool correct_area = false) {
        Polygon result;
        std::array<SourcePoint, 256> ideal{};
        for (std::size_t i = 0; i < ideal.size(); ++i) {
            const double angle = 2 * std::acos(-1.0) * static_cast<double>(i) / 256;
            ideal[i] = {center[0] + radius * std::cos(angle), center[1] + radius * std::sin(angle)};
            result.points.push_back({std::llround(ideal[i][0]), std::llround(ideal[i][1])});
        }
        if (!correct_area)
            return result;
        // I1 patch 2, section 1.7: greedily minimize doubled-area error, keeping each
        // coordinate within one fine DBU of its ideal vertex. Cache once per radius;
        // section 1.7 requires rounding the center separately before translation.
        long double area = 0;
        for (std::size_t i = 0; i < ideal.size(); ++i) {
            const auto& a = result.points[i];
            const auto& b = result.points[(i + 1) % ideal.size()];
            area += static_cast<long double>(a[0]) * b[1] - static_cast<long double>(b[0]) * a[1];
        }
        const long double target = 2 * std::acos(-1.0) * radius * radius;
        for (;;) {
            long double best = std::abs(area - target);
            std::size_t vertex = ideal.size(), axis = 0;
            std::int64_t step = 0, delta = 0;
            for (std::size_t i = 0; i < ideal.size(); ++i) {
                const auto& before = result.points[(i + ideal.size() - 1) % ideal.size()];
                const auto& after = result.points[(i + 1) % ideal.size()];
                for (std::size_t k = 0; k < 2; ++k) {
                    for (const std::int64_t change : {-1, 1}) {
                        if (std::abs(result.points[i][k] + change - ideal[i][k]) > 1)
                            continue;
                        const auto difference =
                            change * (k == 0 ? after[1] - before[1] : before[0] - after[0]);
                        const auto error = std::abs(area + difference - target);
                        if (error < best) {
                            best = error;
                            vertex = i;
                            axis = k;
                            step = change;
                            delta = difference;
                        }
                    }
                }
            }
            if (vertex == ideal.size())
                break;
            result.points[vertex][axis] += step;
            area += delta;
        }
        return result;
    }
    static Clipper2Lib::Paths64 to_paths(const std::vector<Polygon>& polygons, bool positive) {
        Clipper2Lib::Paths64 paths;
        for (const auto& polygon : polygons) {
            if (polygon.points.size() < 3)
                continue;
            Clipper2Lib::Path64 path;
            for (const auto& p : polygon.points)
                path.push_back({p[0], p[1]});
            const double area = Clipper2Lib::Area(path);
            if (std::abs(area) < 1)
                continue;
            if (positive && area < 0)
                std::reverse(path.begin(), path.end());
            paths.push_back(std::move(path));
        }
        return paths;
    }
    // Resolve deferred definitions and compact layers before computing any via indices.
    void resolve() {
        for (auto& t : deferred_traces)
            draw_trace(t);
        deferred_traces.clear();
        auto& reports = model.report.unsupported;
        std::vector<EcadLayer> retained;
        std::vector<UnsupportedElement> additions;
        std::set<std::string> seen, omitted_masks;
        auto resolve_material = [&](EcadLayer& layer, std::size_t i) {
            if (layer.material.empty() && !explicit_materials.count(i)) {
                const auto ref = stack_specs.find(i);
                if (ref != stack_specs.end()) {
                    const auto material = materials.find(ref->second);
                    if (material != materials.end())
                        layer.material = material->second;
                }
            }
        };
        layer_index.clear();
        for (std::size_t i = 0; i < model.layers.size(); ++i) {
            auto& layer = model.layers[i];
            auto d = layer_defs.find(layer.name);
            if (d != layer_defs.end()) {
                if (layer.function.empty())
                    layer.function = d->second.first;
                const auto kind = classify(layer.function);
                const bool first = seen.insert(layer.name).second;
                if (kind != Kind::copper && kind != Kind::dielectric) {
                    if (first) {
                        const auto& f = layer.function;
                        const auto k = classify(f);
                        if (k == Kind::mask) {
                            omitted_masks.insert(layer.name);
                            resolve_material(layer, i);
                            model.omitted_masks.push_back({layer, retained.size()});
                        }
                        const auto element = k == Kind::mask ? "SolderMask:" + layer.name
                                             : k == Kind::skipped
                                                 ? "SkippedLayer:" + layer.name + ":" + f
                                                 : "LayerFunction:" + f + ":" + layer.name;
                        const auto zero = explicit_zero_thickness.find(i);
                        const bool paste =
                            (uppercase(f) == "SOLDERPASTE" || uppercase(f) == "PASTEMASK") &&
                            zero != explicit_zero_thickness.end() &&
                            stack_layer_counts[layer.name] == 1;
                        // Zero-volume paste has no steady-state thermal domain. Preserve
                        // the source diagnostic and its explicit thickness evidence.
                        additions.push_back({"IMPORT_UNSUPPORTED_ELEMENT",
                                             element,
                                             paste ? zero->second : 0,
                                             paste ? "zero-thickness-paste" : ""});
                    }
                    continue;
                }
                layer.copper = layer.copper || classify(layer.function) == Kind::copper;
            }
            resolve_material(layer, i);
            layer_index[layer.name] = retained.size();
            retained.push_back(std::move(layer));
        }
        model.layers = std::move(retained);
        resolve_user_circles();
        auto valid_opening = [&](const auto& artwork, const auto& pad) {
            const double radius = artwork.radius_m / opening_context->dbu_m;
            const double cx = pad.source_center_m[0] / opening_context->dbu_m;
            const double cy = pad.source_center_m[1] / opening_context->dbu_m;
            constexpr double limit = static_cast<double>(Clipper2Lib::MAX_COORD);
            return std::isfinite(radius) && radius > 0 && std::isfinite(cx) && std::isfinite(cy) &&
                   std::abs(cx) + radius < limit && std::abs(cy) + radius < limit;
        };
        std::map<std::size_t, std::string> opening_spr_slots;
        for (const auto& artwork : deferred_artwork) {
            if (standard_id_counts[circle_uses[artwork.use].id] != 1)
                continue;
            const auto& pad = pending[artwork.pad];
            if (!pad.oval_transform_supported)
                continue;
            if (opening_context && omitted_masks.count(pad.layer) &&
                artwork.shape == Artwork::Shape::circle) {
                const double radius = artwork.radius_m / opening_context->dbu_m;
                const double cx = pad.source_center_m[0] / opening_context->dbu_m;
                const double cy = pad.source_center_m[1] / opening_context->dbu_m;
                if (!valid_opening(artwork, pad))
                    continue;
                opening_spr_slots.emplace(circle_uses[artwork.use].slot, pad.layer);
                auto [it, inserted] = opening_templates.try_emplace(radius);
                if (inserted)
                    it->second = circle_polygon({0, 0}, radius, true);
                Polygon polygon = it->second;
                const auto x = std::llround(cx);
                const auto y = std::llround(cy);
                for (auto& v : polygon.points) {
                    v[0] += x;
                    v[1] += y;
                }
                auto& opening = opening_context->layers[pad.layer];
                opening.openings.push_back(std::move(polygon));
                opening.opening_lines.insert(circle_uses[artwork.use].line);
                continue;
            }
            auto li = layer_index.find(pad.layer);
            if (li == layer_index.end() || skipped(pad.layer))
                continue;
            const auto center = pad.via.position;
            Polygon polygon;
            const bool oval = artwork.shape == Artwork::Shape::oval;
            if (oval && !pad.oval_transform_supported)
                continue;
            // Equal dimensions use the established Circle vertices, independent of rotation.
            if (artwork.shape == Artwork::Shape::rectangle) {
                if (!pad.oval_transform_supported)
                    continue;
                const double angle = std::remainder(pad.rotation, 360.0) * std::acos(-1.0) / 180;
                const double c = std::cos(angle), sn = std::sin(angle);
                Clipper2Lib::Path64 ring;
                bool invalid = false;
                for (const auto& corner :
                     std::array<std::array<double, 2>, 4>{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}}) {
                    const double x = corner[0] * artwork.width / 2;
                    const double y = corner[1] * artwork.height / 2;
                    const double px = center[0] + x * c - y * sn;
                    const double py = center[1] + x * sn + y * c;
                    constexpr double limit = static_cast<double>(Clipper2Lib::MAX_COORD);
                    if (!std::isfinite(px) || !std::isfinite(py) || std::abs(px) >= limit ||
                        std::abs(py) >= limit) {
                        invalid = true;
                        break;
                    }
                    ring.push_back({std::llround(px), std::llround(py)});
                }
                if (invalid || ring.size() != 4 || std::abs(Clipper2Lib::Area(ring)) < 1.0)
                    continue;
                for (const auto& v : ring)
                    polygon.points.push_back({v.x, v.y});
            } else if (!oval || artwork.width == artwork.height) {
                const double radius = oval ? artwork.width / 2 : artwork.radius;
                Clipper2Lib::Path64 ring;
                bool invalid = false;
                constexpr double limit = static_cast<double>(Clipper2Lib::MAX_COORD);
                if (oval && (!std::isfinite(radius) ||
                             std::abs(static_cast<double>(center[0])) + radius >= limit ||
                             std::abs(static_cast<double>(center[1])) + radius >= limit))
                    continue;
                polygon = circle_polygon(
                    {static_cast<double>(center[0]), static_cast<double>(center[1])}, radius);
                if (oval) {
                    constexpr double limit = static_cast<double>(Clipper2Lib::MAX_COORD);
                    for (const auto& v : polygon.points) {
                        if (std::abs(static_cast<double>(v[0])) >= limit ||
                            std::abs(static_cast<double>(v[1])) >= limit) {
                            invalid = true;
                            break;
                        }
                        ring.push_back({v[0], v[1]});
                    }
                }
                if (oval &&
                    (invalid || ring.size() != 256 || std::abs(Clipper2Lib::Area(ring)) < 1.0))
                    continue;
            } else {
                const double a = std::max(artwork.width, artwork.height) / 2;
                const double r = std::min(artwork.width, artwork.height) / 2;
                const double s = a - r;
                const double pi = std::acos(-1.0);
                const double rotation = std::remainder(pad.rotation, 360.0) * pi / 180;
                const double c = std::cos(rotation), sn = std::sin(rotation);
                Clipper2Lib::Path64 ring;
                bool invalid = false;
                for (int end = 0; end < 2 && !invalid; ++end) {
                    for (int i = 0; i <= 128; ++i) {
                        const double angle = -pi / 2 + end * pi + pi * i / 128;
                        double x = (end == 0 ? s : -s) + r * std::cos(angle);
                        double y = r * std::sin(angle);
                        if (artwork.width < artwork.height) {
                            const double previous_x = x;
                            x = -y;
                            y = previous_x;
                        }
                        const double px = center[0] + x * c - y * sn;
                        const double py = center[1] + x * sn + y * c;
                        // Stay in Clipper's coordinate range, including enormous finite inputs.
                        constexpr double limit = static_cast<double>(Clipper2Lib::MAX_COORD);
                        if (!std::isfinite(px) || !std::isfinite(py) || std::abs(px) >= limit ||
                            std::abs(py) >= limit) {
                            invalid = true;
                            break;
                        }
                        ring.push_back({std::llround(px), std::llround(py)});
                    }
                }
                if (invalid || ring.size() != 258 || std::abs(Clipper2Lib::Area(ring)) < 1.0)
                    continue;
                for (const auto& v : ring)
                    polygon.points.push_back({v.x, v.y});
            }
            emit_pad_geometry(artwork.pad,
                              std::move(polygon),
                              artwork.shape == Artwork::Shape::circle ? artwork.radius_m : 0);
            circle_uses[artwork.use].modeled = true;
        }
        resolve_padstack_geometry(opening_spr_slots);
        resolve_pin_pairs();
        for (const auto& use : circle_uses)
            if (use.pad < pending.size() && pending[use.pad].pin_refs &&
                !paired_pads.contains(use.pad))
                opening_spr_slots.erase(use.slot);
        resolve_metadata();
        resolve_slots();
        for (const auto& use : circle_uses)
            if (use.modeled)
                reports[use.slot] = {};
        if (opening_context) {
            for (std::size_t slot = 0; slot < reports.size(); ++slot) {
                const auto& report = reports[slot];
                if (report.element != "StandardPrimitiveRef")
                    continue;
                const auto opening = opening_spr_slots.find(slot);
                opening_context->spr_references[report.line].push_back(
                    {opening == opening_spr_slots.end() ? "" : opening->second});
            }
        }
        // Trace and reference slots must stay valid until all deferred work is resolved.
        reports.erase(std::remove_if(reports.begin(),
                                     reports.end(),
                                     [](const auto& r) { return r.element.empty(); }),
                      reports.end());
        // Merge overlapping copper artwork and traces before computing their area.
        for (auto& layer : model.layers) {
            auto& polygons = layer.polygons;
            if (polygons.size() < 2)
                continue;
            polygons = detail::polygons_from_paths(
                Clipper2Lib::Union(to_paths(polygons, true), Clipper2Lib::FillRule::NonZero));
        }
        if (opening_context) {
            const auto profile = to_paths({opening_profile}, false);
            for (auto& [name, opening] : opening_context->layers) {
                const auto united = Clipper2Lib::Union(to_paths(opening.openings, true),
                                                       Clipper2Lib::FillRule::NonZero);
                opening.openings = detail::polygons_from_paths(
                    Clipper2Lib::Intersect(united, profile, Clipper2Lib::FillRule::NonZero));
            }
        }
        model.report.unsupported.insert(
            model.report.unsupported.begin(), additions.begin(), additions.end());
        std::stable_sort(circle_uses.begin(), circle_uses.end(), [](const auto& a, const auto& b) {
            return a.line < b.line;
        });
        std::set<std::pair<std::string, std::uint64_t>> reported_circles, reported_ovals;
        for (const auto& use : circle_uses) {
            // Solder mask is deliberately omitted and already has its own diagnostic.
            if (omitted_masks.count(use.layer))
                continue;
            if (!use.modeled && circles.count(use.id) &&
                reported_circles.emplace(use.id, use.line).second)
                reports.push_back({"IMPORT_UNSUPPORTED_ELEMENT", "Circle", use.line});
            if (!use.modeled && use.pad < pending.size() && oval_ids.count(use.id) &&
                reported_ovals.emplace(use.id, use.line).second)
                reports.push_back({"IMPORT_UNSUPPORTED_ELEMENT", "Oval", use.line});
        }
        for (std::size_t ci = 0; ci < model.components.size(); ++ci) {
            auto& c = model.components[ci];
            auto pkg = packages.find(c.package);
            if (pkg == packages.end()) {
                model.report.unsupported.push_back(
                    {"IMPORT_UNSUPPORTED_ELEMENT", "PackageRef:" + c.package, 0});
                continue;
            }
            auto transform = [&](SourcePoint p) {
                const double t = c.rotation_degrees * std::acos(-1.0) / 180;
                const double x = c.mirror ? -static_cast<double>(p[0]) : static_cast<double>(p[0]);
                return std::array<std::int64_t, 2>{
                    std::llround(component_origins[ci][0] + x * std::cos(t) - p[1] * std::sin(t)),
                    std::llround(component_origins[ci][1] + x * std::sin(t) + p[1] * std::cos(t))};
            };
            c.outline = pkg->second.outline;
            c.pads = pkg->second.pads;
            for (const auto& side : side_views)
                if (side.owner == c.package && side.valid) {
                    c.other_side_outline.points.clear();
                    for (const auto& p : side.points)
                        c.other_side_outline.points.push_back(transform(p));
                    if (line_widths.contains(side.line))
                        c.other_side_outline_width_m = line_widths.at(side.line) * units_to_m;
                }
            for (std::size_t i = 0; i < c.outline.points.size(); ++i)
                c.outline.points[i] = transform(package_points[c.package][i]);
            for (std::size_t i = 0; i < c.pads.size(); ++i)
                c.pads[i].position = transform(package_pins[c.package][i]);
        }
        std::map<std::pair<std::size_t, std::size_t>, std::size_t> missing_plating;
        std::size_t via_index = 0;
        std::set<std::string> via_names;
        for (auto& p : pending) {
            // Copper pad instances describe artwork, not additional drilled vias.
            if (p.artwork)
                continue;
            if (!p.via.padstack.empty()) {
                auto h = holes.find(p.via.padstack);
                if (h == holes.end()) {
                    model.report.unsupported.push_back(
                        {"IMPORT_UNSUPPORTED_ELEMENT", "PadstackRef:" + p.via.padstack, 0});
                    continue;
                }
                p.diameter = h->second.diameter;
                p.plated = h->second.plated;
            }
            if (!p.plated)
                continue;
            p.via.parse_index = via_index++;
            const auto raw_name = p.via.id;
            if (raw_name.empty() || !via_names.insert(raw_name).second)
                p.via.id = raw_name + "#" + std::to_string(p.via.parse_index);
            auto span = spans.find(p.layer);
            if (span != spans.end()) {
                p.via.start_layer = span->second.first;
                p.via.end_layer = span->second.second;
            }
            auto a = layer_index.find(p.via.start_layer), b = layer_index.find(p.via.end_layer);
            auto thickness = plating.find(p.spec.empty() ? layer_specs[p.layer] : p.spec);
            if (a == layer_index.end() || b == layer_index.end() ||
                !model.layers[a->second].copper || !model.layers[b->second].copper ||
                !std::isfinite(p.via.position[0]) || !std::isfinite(p.via.position[1]) ||
                p.diameter <= 0 || (thickness != plating.end() && thickness->second <= 0)) {
                model.report.unsupported.push_back(
                    {"IMPORT_UNSUPPORTED_ELEMENT", "ViaGeometry:" + p.via.id, 0});
                continue;
            }
            // Preserve identity after validating the original Hole geometry,
            // before either the file-plating or material-map restoration path.
            // A stack need not define a drill: the Hole supplies its own diameter.
            if (p.via.padstack.empty() && !p.source_geometry.empty() &&
                padstack_counts[p.source_geometry] == 1)
                p.via.padstack = p.source_geometry;
            if (thickness == plating.end()) {
                ++missing_plating[{a->second, b->second}];
                model.vias_missing_plating.push_back({p.via.id,
                                                      p.via.start_layer,
                                                      p.via.end_layer,
                                                      p.via.position,
                                                      p.diameter,
                                                      p.via.parse_index,
                                                      p.via.slot_length_dbu,
                                                      p.via.slot_angle_rad,
                                                      p.via.padstack,
                                                      p.via.net,
                                                      p.via.source_line});
                continue;
            }
            p.via.plating_source = "file";
            const auto& selected_spec = p.spec.empty() ? layer_specs[p.layer] : p.spec;
            p.via.plating_reference = "file:" + selected_spec;
            p.via.plating_thickness_m = plating_m.at(selected_spec);
            p.via.outer_radius_dbu = p.diameter / 2;
            p.via.inner_radius_dbu = std::max(0.0, p.diameter / 2 - thickness->second);
            for (auto i = std::min(a->second, b->second) + 1; i < std::max(a->second, b->second);
                 ++i)
                if (!model.layers[i].copper)
                    p.via.dielectric_layers.push_back(i);
            model.vias.push_back(std::move(p.via));
        }
        for (const auto& [pair, count] : missing_plating)
            model.report.unsupported.push_back(
                {"IMPORT_UNSUPPORTED_ELEMENT",
                 "ViaPlatingMissing:" + model.layers[pair.first].name + ":" +
                     model.layers[pair.second].name + ":" + std::to_string(count),
                 0});
        detail::rebuild_via_fractions(model, &failure, via_fraction_policy);
    }
    std::vector<std::string> path;
    std::map<std::string, std::size_t> layer_index;
    std::map<std::string, std::pair<std::string, bool>> layer_defs;
    double units_to_m = 1e-3;
    std::string current_layer;
    struct Trace {
        Clipper2Lib::Path64 path;
        double width = 0;
        bool inline_width = false, arc = false;
        std::string ref, layer, end;
        double unit = 1e-3;
        std::size_t slot = 0;
        std::uint64_t line = 0;
    };
    Trace trace;
    std::map<std::string, double> line_widths;
    bool in_trace = false;
    std::vector<Trace> deferred_traces;
    std::set<std::string> duplicate_ids, missing_ids, missing_layers, end_layers;
    std::map<std::string, double> circles, circle_diameters_m;
    std::map<std::string, std::size_t> standard_id_counts;
    struct DormantPrimitive {
        bool valid = true;
        unsigned shapes = 0;
        std::string units;
    };
    std::map<std::string, DormantPrimitive> dormant_primitives;
    std::map<std::string, bool> dormant_stacks;
    std::string dormant_dictionary_units;
    bool dormant_dictionary_valid = true;
    struct Oval {
        double width, height;
    };
    std::map<std::string, Oval> ovals, rectangles;
    std::set<std::string> oval_ids;
    std::string standard;
    struct CircleUse {
        std::string id, layer;
        std::uint64_t line;
        std::size_t slot;
        bool modeled = false;
        std::size_t pad = std::numeric_limits<std::size_t>::max();
    };
    std::vector<CircleUse> circle_uses;
    struct Artwork {
        std::size_t pad, use;
        double radius;
        enum class Shape { circle, oval, rectangle } shape = Shape::circle;
        double width = 0, height = 0;
        double radius_m = 0;
    };
    std::vector<Artwork> deferred_artwork;
    struct StandardEntry {
        std::size_t depth, slot;
        bool consumed = false;
    };
    struct StandardDictionary {
        std::size_t depth, slot, entries = 0;
        bool consumed = true;
    };
    std::vector<StandardEntry> standard_entries;
    std::vector<StandardDictionary> standard_dictionaries;
    std::size_t dictionary_user_depth = 0, entry_user_depth = 0;
    struct UserSpecial {
        std::size_t depth;
        std::uint64_t line;
        bool dictionary, layer, reported = false;
    };
    std::vector<UserSpecial> user_specials;

    struct UserCircle {
        double diameter = 0, width = 0;
        std::string line_ref;
        bool hollow = false, valid = true;
        unsigned circles = 0;
    };
    std::map<std::string, UserCircle> user_circles;
    std::string user_id, line_entry;
    std::map<std::string, unsigned> user_counts;
    struct UserUse {
        std::string id;
        std::size_t pad, slot;
    };
    std::vector<UserUse> user_uses;
    void resolve_user_circles() {
        for (const auto& use : user_uses) {
            auto it = user_circles.find(use.id);
            if (use.id.empty() || it == user_circles.end() || user_counts[use.id] != 1)
                continue;
            const auto& d = it->second;
            double width = d.width;
            if (!d.line_ref.empty()) {
                auto w = line_widths.find(d.line_ref);
                if (w == line_widths.end() || duplicate_ids.count(d.line_ref))
                    continue;
                width = w->second;
            }
            if (!d.valid || d.circles != 1 || d.diameter <= 0 || (d.hollow && width <= 0))
                continue;
            const auto& pad = pending[use.pad];
            if (!pad.oval_transform_supported)
                continue;
            auto layer = layer_index.find(pad.layer);
            if (layer == layer_index.end() || skipped(pad.layer))
                continue;
            const double outer = (d.diameter + width) * scale() / 2;
            const double inner = d.hollow ? std::max(0.0, d.diameter - width) * scale() / 2 : 0;
            constexpr double limit = static_cast<double>(Clipper2Lib::MAX_COORD);
            if (!std::isfinite(outer) || outer <= 0 ||
                std::abs(static_cast<double>(pad.via.position[0])) + outer >= limit ||
                std::abs(static_cast<double>(pad.via.position[1])) + outer >= limit)
                continue;
            SourcePoint center{static_cast<double>(pad.via.position[0]),
                               static_cast<double>(pad.via.position[1])};
            auto outside = circle_polygon(center, outer);
            if (inner <= 0)
                emit_pad_geometry(use.pad, std::move(outside));
            else {
                auto inside = circle_polygon(center, inner);
                for (std::size_t i = 0; i < outside.points.size(); ++i) {
                    const auto j = (i + 1) % outside.points.size();
                    Polygon piece;
                    piece.points = {
                        outside.points[i], outside.points[j], inside.points[j], inside.points[i]};
                    emit_pad_geometry(use.pad, std::move(piece));
                }
            }
            model.report.unsupported[use.slot] = {};
        }
    }

    // A definition is consumed only after every matching layer instance has geometry evidence.
    // The net belongs to the uniquely placed copper instance, never to the mask.
    // Keep the source slots until all geometry and ownership checks have succeeded.
    void resolve_pin_pairs() {
        using Key = std::pair<std::string, std::string>;
        std::map<Key, std::vector<std::size_t>> groups;
        std::map<std::size_t, std::vector<const CircleUse*>> uses;
        for (const auto& use : circle_uses)
            if (use.pad < pending.size())
                uses[use.pad].push_back(&use);
        for (std::size_t i = 0; i < pending.size(); ++i)
            if (pending[i].pin_refs)
                groups[{pending[i].component_ref, pending[i].pin_ref}].push_back(i);
        for (const auto& [key, indices] : groups) {
            if (key.first.empty() || key.second.empty() || indices.size() != 2)
                continue;
            auto copper = indices[0], mask = indices[1];
            if (pending[copper].layer == "F.Mask" || pending[copper].layer == "B.Mask")
                std::swap(copper, mask);
            const auto& c = pending[copper];
            const auto& m = pending[mask];
            const bool layers =
                ((c.layer == "LAND_TOP" || c.layer == "F.Cu") && m.layer == "F.Mask") ||
                ((c.layer == "LAND_BOTTOM" || c.layer == "B.Cu") && m.layer == "B.Mask");
            const auto mask_def = layer_defs.find(m.layer);
            if (!layers || mask_def == layer_defs.end() ||
                classify(mask_def->second.first) != Kind::mask || c.pin_refs != 1 ||
                m.pin_refs != 1 || c.net.empty() || !m.net.empty() || c.via.padstack.empty() ||
                c.via.padstack != m.via.padstack || padstack_counts[c.via.padstack] != 1 ||
                c.locations != 1 || m.locations != 1 || !c.location_valid || !m.location_valid ||
                !c.oval_transform_supported || !m.oval_transform_supported ||
                !proven_pin_geometry.contains(copper) || uses[copper].size() != 1 ||
                uses[mask].size() != 1 || uses[copper][0]->id != uses[mask][0]->id)
                continue;
            const auto close = [](double a, double b) {
                return std::abs(a - b) <= 1e-15 + 1e-12 * std::max(std::abs(a), std::abs(b));
            };
            if (!close(c.source_center_m[0], m.source_center_m[0]) ||
                !close(c.source_center_m[1], m.source_center_m[1]) || c.mirror != m.mirror ||
                !close(std::remainder(c.rotation - m.rotation, 360.0), 0))
                continue;
            // Circle openings are the only supported mask primitive here. Unknown
            // shape/duplicate IDs stay diagnosed even when the reference names agree.
            const auto& id = uses[mask][0]->id;
            if (!circles.contains(id) || standard_id_counts[id] != 1)
                continue;
            paired_pads.insert(copper);
            paired_pads.insert(mask);
            if (opening_context)
                opening_context->pin_copper.push_back(
                    {key.first, key.second, c.net, c.layer, pad_geometry.at(copper)});
            for (const auto i : indices)
                for (const auto slot : pending[i].pin_slots)
                    model.report.unsupported[slot] = {};
        }
    }
    void resolve_padstack_geometry(const std::map<std::size_t, std::string>& openings) {
        using Key = std::tuple<bool, std::string, std::string>;
        const auto key = [](const PadDefinitionGeometry& d) {
            return Key{d.pin_definition, d.owner, d.pin_definition ? d.pin_name : d.layer};
        };
        std::map<Key, std::size_t> definition_counts;
        std::map<Key, std::vector<std::size_t>> instances;
        std::vector<std::size_t> feature_counts(pending.size()), modeled_features(pending.size());
        for (const auto& use : circle_uses)
            if (use.pad < pending.size()) {
                ++feature_counts[use.pad];
                if (use.modeled || openings.contains(use.slot))
                    ++modeled_features[use.pad];
            }
        for (const auto& d : pad_geometry_definitions)
            ++definition_counts[key(d)];
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const auto& p = pending[i];
            instances[{false, p.via.padstack, p.layer}].push_back(i);
            if (p.pin_refs == 1)
                for (const auto& component : model.components)
                    if (component.id == p.component_ref)
                        instances[{true, component.package, p.pin_ref}].push_back(i);
        }
        for (const auto& d : pad_geometry_definitions) {
            if (!d.valid || d.references != 1 ||
                (d.pin_definition
                     ? package_counts[d.owner] != 1 || pin_counts[{d.owner, d.pin_name}] != 1
                     : padstack_counts[d.owner] != 1) ||
                !d.local.oval_transform_supported)
                continue;
            if (definition_counts[key(d)] != 1)
                continue;
            std::vector<Polygon> shape;
            if (d.user) {
                const auto it = user_circles.find(d.primitive);
                if (it == user_circles.end() || user_counts[d.primitive] != 1)
                    continue;
                const auto& u = it->second;
                double width = u.width;
                if (!u.line_ref.empty()) {
                    const auto line = line_widths.find(u.line_ref);
                    if (line == line_widths.end() || duplicate_ids.count(u.line_ref))
                        continue;
                    width = line->second;
                }
                if (!u.valid || u.circles != 1 || u.diameter <= 0 || (u.hollow && width <= 0))
                    continue;
                const double outer = (u.diameter + width) * scale() / 2;
                if (!std::isfinite(outer) || outer <= 0 ||
                    outer >= static_cast<double>(Clipper2Lib::MAX_COORD))
                    continue;
                auto outside = circle_polygon({0, 0}, outer);
                if (u.hollow && u.diameter > width) {
                    const auto inside = circle_polygon({0, 0}, (u.diameter - width) * scale() / 2);
                    for (std::size_t i = 0; i < outside.points.size(); ++i) {
                        const auto j = (i + 1) % outside.points.size();
                        Polygon piece;
                        piece.points = {outside.points[i],
                                        outside.points[j],
                                        inside.points[j],
                                        inside.points[i]};
                        shape.push_back(std::move(piece));
                    }
                } else
                    shape.push_back(std::move(outside));
            } else {
                if (standard_id_counts[d.primitive] != 1)
                    continue;
                if (circles.count(d.primitive)) {
                    if (circles.at(d.primitive) >= static_cast<double>(Clipper2Lib::MAX_COORD))
                        continue;
                    shape.push_back(circle_polygon({0, 0}, circles.at(d.primitive) / 2));
                } else if (rectangles.count(d.primitive)) {
                    const auto r = rectangles.at(d.primitive);
                    if (std::max(r.width, r.height) >= static_cast<double>(Clipper2Lib::MAX_COORD))
                        continue;
                    Polygon polygon;
                    for (const auto& corner :
                         std::array<SourcePoint, 4>{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}})
                        polygon.points.push_back({std::llround(corner[0] * r.width / 2),
                                                  std::llround(corner[1] * r.height / 2)});
                    shape.push_back(std::move(polygon));
                } else if (ovals.count(d.primitive)) {
                    const auto r = ovals.at(d.primitive);
                    if (std::max(r.width, r.height) >= static_cast<double>(Clipper2Lib::MAX_COORD))
                        continue;
                    const double radius = std::min(r.width, r.height) / 2;
                    const double offset = std::max(r.width, r.height) / 2 - radius;
                    Polygon polygon;
                    for (int end = 0; end < 2; ++end)
                        for (int i = 0; i <= 128; ++i) {
                            const double angle = -std::numbers::pi / 2 + end * std::numbers::pi +
                                                 std::numbers::pi * i / 128;
                            double x = (end == 0 ? offset : -offset) + radius * std::cos(angle);
                            double y = radius * std::sin(angle);
                            if (r.width < r.height) {
                                const double previous = x;
                                x = -y;
                                y = previous;
                            }
                            polygon.points.push_back({std::llround(x), std::llround(y)});
                        }
                    shape.push_back(std::move(polygon));
                } else
                    continue;
            }
            bool used = false, complete = true;
            std::size_t compared = 0, conflicts = 0, overrides = 0;
            for (const auto i : instances[key(d)]) {
                auto& p = pending[i];
                const auto layer = layer_index.find(p.layer);
                if (layer == layer_index.end() || !model.layers[layer->second].copper)
                    continue;
                Pending placement = p;
                if (d.pin_definition) {
                    if (p.pin_refs != 1 || p.pin_ref != d.pin_name)
                        continue;
                    std::size_t count = 0;
                    for (std::size_t ci = 0; ci < model.components.size(); ++ci) {
                        const auto& component = model.components[ci];
                        if (component.id != p.component_ref)
                            continue;
                        ++count;
                        if (component.package != d.owner || !placed_components.contains(ci)) {
                            count += 2;
                            continue;
                        }
                        placement.via.position = component_origins[ci];
                        placement.source_center_m = {component_origins[ci][0] * model.dbu_m,
                                                     component_origins[ci][1] * model.dbu_m};
                        placement.rotation = component.rotation_degrees;
                        placement.mirror = component.mirror;
                    }
                    if (count != 1)
                        continue;
                } else if (p.via.padstack != d.owner || p.layer != d.layer)
                    continue;
                used = true;
                if (!p.oval_transform_supported) {
                    complete = false;
                    continue;
                }
                auto transformed = shape;
                bool valid = true;
                const auto transform = [&](SourcePoint point, const Pending& placement) {
                    if (placement.mirror)
                        point[0] = -point[0];
                    const double angle = placement.rotation * std::numbers::pi / 180;
                    return SourcePoint{point[0] * std::cos(angle) - point[1] * std::sin(angle) +
                                           placement.via.position[0],
                                       point[0] * std::sin(angle) + point[1] * std::cos(angle) +
                                           placement.via.position[1]};
                };
                for (auto& polygon : transformed) {
                    for (auto& point : polygon.points) {
                        const auto q = transform(transform({static_cast<double>(point[0]),
                                                            static_cast<double>(point[1])},
                                                           d.local),
                                                 placement);
                        constexpr double limit = static_cast<double>(Clipper2Lib::MAX_COORD);
                        if (!std::isfinite(q[0]) || !std::isfinite(q[1]) ||
                            std::abs(q[0]) >= limit || std::abs(q[1]) >= limit) {
                            valid = false;
                            break;
                        }
                        point = {std::llround(q[0]), std::llround(q[1])};
                    }
                    // Preserve the relative winding of HOLLOW rings after reflection.
                    if (placement.mirror != d.local.mirror)
                        std::reverse(polygon.points.begin(), polygon.points.end());
                }
                if (!valid) {
                    complete = false;
                    continue;
                }
                if (d.pin_definition && circles.contains(d.primitive)) {
                    // A circle is invariant under rotation/reflection. Transform its
                    // source center before tessellating, rather than rotating already
                    // rounded vertices (which can create spurious one-DBU XOR slivers).
                    double x = d.local.source_center_m[0] / model.dbu_m;
                    const double y = d.local.source_center_m[1] / model.dbu_m;
                    if (placement.mirror)
                        x = -x;
                    const double angle = placement.rotation * std::numbers::pi / 180;
                    const SourcePoint center{placement.source_center_m[0] / model.dbu_m +
                                                 x * std::cos(angle) - y * std::sin(angle),
                                             placement.source_center_m[1] / model.dbu_m +
                                                 x * std::sin(angle) + y * std::cos(angle)};
                    bool same_center = true;
                    for (std::size_t axis = 0; axis < 2; ++axis) {
                        const double actual = p.source_center_m[axis] / model.dbu_m;
                        same_center &=
                            std::isfinite(center[axis]) &&
                            std::abs(center[axis] - actual) <=
                                1e-8 + 1e-14 * std::max(std::abs(center[axis]), std::abs(actual));
                    }
                    if (!same_center) {
                        complete = false;
                        continue;
                    }
                    transformed = {circle_polygon({static_cast<double>(p.via.position[0]),
                                                   static_cast<double>(p.via.position[1])},
                                                  circles.at(d.primitive) / 2)};
                }
                const auto candidate = to_paths(transformed, false);
                const auto existing = pad_geometry.find(i);
                if (existing != pad_geometry.end()) {
                    ++compared;
                    if (!Clipper2Lib::Xor(candidate,
                                          to_paths(existing->second, false),
                                          Clipper2Lib::FillRule::NonZero)
                             .empty()) {
                        // IPC-2581C 8.2.3.10.3: Pad's Feature specifies the individual
                        // image; padstackDefRef links its stack/layer characteristics.
                        // A resolved explicit image supersedes the stack's template,
                        // without emitting the template as additional copper. Pin
                        // proofs still require exact contour equality. Require a
                        // unique feature and coincident source origins for linkage.
                        double x = d.local.source_center_m[0];
                        const double y = d.local.source_center_m[1];
                        if (p.mirror)
                            x = -x;
                        const double angle = p.rotation * std::numbers::pi / 180;
                        const SourcePoint center{
                            p.source_center_m[0] + x * std::cos(angle) - y * std::sin(angle),
                            p.source_center_m[1] + x * std::sin(angle) + y * std::cos(angle)};
                        bool same_center = true;
                        for (std::size_t axis = 0; axis < 2; ++axis) {
                            const double expected = center[axis] / model.dbu_m;
                            const double actual = p.source_center_m[axis] / model.dbu_m;
                            same_center &=
                                std::isfinite(expected) &&
                                std::abs(expected - actual) <=
                                    1e-8 + 1e-14 * std::max(std::abs(expected), std::abs(actual));
                        }
                        if (!d.pin_definition && p.artwork && p.locations == 1 &&
                            p.location_valid && feature_counts[i] == 1 &&
                            modeled_features[i] == 1 && same_center)
                            ++overrides;
                        else {
                            complete = false;
                            ++conflicts;
                        }
                    } else if (d.pin_definition)
                        proven_pin_geometry.insert(i);
                } else if (p.artwork || d.pin_definition) {
                    complete = false; // Explicit but unresolved geometry must still block.
                } else {
                    for (auto& polygon : transformed)
                        emit_pad_geometry(i, std::move(polygon));
                    p.artwork = true;
                }
            }
            // IPC-2581C 8.2.3.2.2 and 8.2.3.10.3: a layer template is
            // not an instruction to instantiate copper on every referenced stack.
            // Retain both source records; qualify only a fully parsed template and
            // fully resolved explicit uses elsewhere. Unknown layers/uses still block.
            const auto target = layer_index.find(d.layer);
            bool referenced = false, resolved = true;
            for (std::size_t i = 0; i < pending.size(); ++i) {
                const auto& p = pending[i];
                if (p.via.padstack != d.owner)
                    continue;
                referenced = true;
                resolved &= (layer_index.contains(p.layer) ||
                             (layer_defs.contains(p.layer) &&
                              classify(layer_defs.at(p.layer).first) == Kind::mask)) &&
                            p.locations == 1 && p.location_valid && p.oval_transform_supported &&
                            p.artwork && feature_counts[i] == 1 && modeled_features[i] == 1;
            }
            const auto primitive = dormant_primitives.find(d.primitive);
            const auto matching_units = [&](const std::string& units) {
                return units.empty() ||
                       (units == "MILLIMETER" && std::abs(units_to_m - 1e-3) < 1e-15) ||
                       (units == "MICRON" && std::abs(units_to_m - 1e-6) < 1e-15) ||
                       (units == "INCH" && std::abs(units_to_m - 0.0254) < 1e-15);
            };
            const bool catalog_proven = !d.user && dormant_stacks[d.owner] &&
                                        primitive != dormant_primitives.end() &&
                                        primitive->second.valid && primitive->second.shapes == 1 &&
                                        matching_units(primitive->second.units);
            if (!d.pin_definition && instances[key(d)].empty() && d.catalog_valid &&
                catalog_proven && d.locations == 1 && d.transforms <= 1 &&
                target != layer_index.end() && model.layers[target->second].copper && referenced &&
                resolved) {
                for (const auto slot : {d.slot, d.primitive_slot})
                    if (slot != no_slot)
                        model.report.unsupported[slot].context = "uninstantiated-padstack-layer";
                continue;
            }
            if (used && complete) {
                if (!d.pin_definition && d.slot != no_slot) {
                    auto evidence = model.report.unsupported[d.slot];
                    evidence.code = "IMPORT_GEOMETRY_CHECK";
                    evidence.context = "padstack-instance-image; owner=" + d.owner +
                                       "; layer=" + d.layer +
                                       "; compared=" + std::to_string(compared) +
                                       "; conflicts=" + std::to_string(conflicts) +
                                       "; overrides=" + std::to_string(overrides) +
                                       "; evidence=IPC-2581C-8.2.3.10.3";
                    model.report.geometry_checks.push_back(std::move(evidence));
                }
                if (d.slot != no_slot)
                    model.report.unsupported[d.slot] = {};
                if (d.primitive_slot != no_slot)
                    model.report.unsupported[d.primitive_slot] = {};
            } else if (!d.pin_definition && d.slot != no_slot) {
                // Retain the original element/line and the blocking geometry evidence.
                // A different definition is never added on top of explicit Pad copper.
                model.report.unsupported[d.slot].context =
                    std::string(conflicts ? "padstack-outline-conflict"
                                : !used   ? "padstack-no-copper-instance"
                                          : "padstack-unresolved-instance") +
                    "; owner=" + d.owner + "; layer=" + d.layer +
                    "; compared=" + std::to_string(compared) +
                    "; conflicts=" + std::to_string(conflicts);
            }
        }
    }

    // Only slots and reference ownership are retained, not a second XML tree/report.
    struct Bounds {
        std::array<std::int64_t, 2> lower{}, upper{};
        std::size_t points = 0;
        bool valid = true;
        void add(std::array<std::int64_t, 2> p) {
            for (std::size_t axis = 0; axis < 2; ++axis) {
                lower[axis] = points ? std::min(lower[axis], p[axis]) : p[axis];
                upper[axis] = points ? std::max(upper[axis], p[axis]) : p[axis];
            }
            ++points;
        }
        bool area() const {
            return valid && points >= 3 && lower[0] < upper[0] && lower[1] < upper[1];
        }
        bool same(const Bounds& b) const { return lower == b.lower && upper == b.upper; }
    };
    using IntegerPoint = std::array<std::int64_t, 2>;
    using Ring = std::vector<IntegerPoint>;
    using Endpoints = std::pair<IntegerPoint, IntegerPoint>;
    enum class BoundsKind { profile, features };
    struct BoundsScope {
        std::size_t depth, slot;
        BoundsKind kind;
        Bounds bounds;
        std::vector<Ring> rings{};
        std::vector<Endpoints> lines{};
        std::size_t polygon_depth = 0, polygon_index = 0, line_depth = 0;
        bool geometry_valid = true;
    };
    std::vector<BoundsScope> bounds_scopes;
    std::vector<std::size_t> active_bounds;
    // Outline evidence belongs only to LineDescRef classification, not geometry bounds.
    struct OutlineRefScope {
        std::size_t depth;
        std::string owner;
        Bounds bounds;
        std::size_t read_points = 0;
        bool side_outline = false;
    };
    std::vector<OutlineRefScope> outline_ref_scopes;
    std::vector<std::size_t> active_outline_refs;
    struct Electrical {
        std::size_t depth;
        std::string type;
        bool conductor, valid;
        std::vector<std::size_t> slots;
    };
    std::vector<Electrical> electrical;
    struct EmptyDictionary {
        std::size_t depth, slot;
        bool empty = true;
    };
    std::vector<EmptyDictionary> empty_dictionaries;
    enum class DefinitionKind { pin, padstack, placement };
    struct Definition {
        std::size_t slot;
        DefinitionKind kind;
        std::string owner, pin;
    };
    std::vector<Definition> definitions;
    std::map<std::string, std::size_t> package_counts, padstack_counts;
    std::map<std::pair<std::string, std::string>, std::size_t> pin_counts;
    std::string pin;
    std::set<std::size_t> placed_components;
    std::vector<std::pair<std::size_t, std::size_t>> pad_definitions;
    struct DefinitionEntry {
        std::size_t slot;
        std::string id;
        bool user, owned;
        bool valid = true;
        unsigned descriptions = 0;
        unsigned specials = 0, circles = 0, fills = 0;
    };
    std::size_t active_user_entry = std::numeric_limits<std::size_t>::max(), user_entry_depth = 0;
    std::size_t active_line_entry = std::numeric_limits<std::size_t>::max(), line_entry_depth = 0;
    struct DefinitionDictionary {
        std::size_t depth, slot;
        bool user, valid = true;
        std::vector<std::size_t> entries;
        std::string units{};
    };
    std::vector<DefinitionEntry> definition_entries;
    std::vector<DefinitionDictionary> definition_dictionaries;
    std::vector<std::size_t> active_dictionaries;
    struct DefinitionRef {
        std::string id;
        bool user;
        std::size_t owner;
    };
    std::vector<DefinitionRef> definition_refs;
    static constexpr auto no_slot = std::numeric_limits<std::size_t>::max();
    std::size_t text_property_slot = no_slot, text_property_depth = 0;
    struct CatalogReference {
        std::size_t slot, depth;
        std::string kind, target;
        bool valid;
    };
    std::vector<CatalogReference> catalog_references;
    struct PickupEvidence {
        std::size_t slot, depth;
        std::string owner;
        bool valid;
    };
    std::vector<PickupEvidence> pickup_evidence;
    std::map<std::string, std::map<std::string, unsigned>> catalog_counts;

    bool ancestor(std::string_view name) const {
        return std::find(path.begin(), path.end() - 1, name) != path.end() - 1;
    }
    bool pad_path() const {
        const auto n = path.size();
        return n >= 4 && path[n - 2] == "Pad" && path[n - 3] == "Set" &&
               path[n - 4] == "LayerFeature";
    }
    static bool finite_number(const char* s, double& v) {
        if (!s || !*s)
            return false;
        char* end = nullptr;
        errno = 0;
        v = std::strtod(s, &end);
        return end != s && *end == '\0' && errno != ERANGE && std::isfinite(v);
    }
    bool read_oval(const XML_Char** a, Oval& oval) const {
        if (!finite_number(attr(a, "width"), oval.width) ||
            !finite_number(attr(a, "height"), oval.height))
            return false;
        oval.width *= scale();
        oval.height *= scale();
        return std::isfinite(oval.width) && std::isfinite(oval.height) && oval.width > 0 &&
               oval.height > 0;
    }
    static void read_transform(const XML_Char** a, Pending& p) {
        double rotation = 0, factor = 1;
        const bool valid_rotation =
            !attr(a, "rotation") || finite_number(attr(a, "rotation"), rotation);
        const bool valid_scale =
            !attr(a, "scaleFactor") || finite_number(attr(a, "scaleFactor"), factor);
        const auto mirror = uppercase(value(a, "mirror"));
        const bool unmirrored = !attr(a, "mirror") || mirror == "FALSE" || mirror == "NONE";
        p.mirror = mirror == "TRUE";
        if (valid_rotation)
            p.rotation = rotation;
        // Only exact identity scaling is supported, including for near-unit factors.
        p.oval_transform_supported &=
            valid_rotation && valid_scale && factor == 1 && (unmirrored || p.mirror);
    }
    // Record the original diagnostic positions until forward layer references are resolved.
    // Keep this state off Pending: most inputs consist entirely of round holes and pads.
    struct Slot {
        std::size_t pending_index, report;
        std::size_t oval = no_slot, xform = no_slot;
        Oval dimensions{};
        bool located = false, valid = true;
    };
    std::vector<Slot> slots;
    std::size_t slot_depth = 0;
    void track_slot(const std::string& name, const XML_Char** a) {
        const auto report = model.report.unsupported.size();
        if (!slot_depth) {
            slot_depth = path.size();
            slots.push_back({pending.size(), report});
            auto& p = pending.emplace_back();
            p.layer = current_layer;
            p.net = set_net;
            p.source_geometry = set_geometry;
            p.via.id = value(a, "name");
            p.via.net = p.net;
            p.via.source_line = line_number();
            p.plated = value(a, "platingStatus") != "NONPLATED";
            return;
        }
        auto& slot = slots.back();
        auto& p = pending[slot.pending_index];
        if (path.size() != slot_depth + 1) {
            slot.valid = false;
        } else if (name == "Location" && !slot.located) {
            Bounds bounds;
            slot.valid &= bounds_point(bounds, a, "x", "y");
            p.via.position = source_point(a);
            p.source_center_m = {number(attr(a, "x")) * units_to_m,
                                 number(attr(a, "y")) * units_to_m};
            slot.located = true;
        } else if (name == "Oval" && slot.oval == no_slot) {
            slot.oval = report;
            slot.valid &= read_oval(a, slot.dimensions);
        } else if (name == "Xform" && slot.xform == no_slot) {
            slot.xform = report;
            read_transform(a, p);
        } else if (name == "SpecRef") {
            p.spec = value(a, "id");
        } else {
            // Includes duplicate shape, location or transform and unsupported geometry.
            slot.valid = false;
        }
    }
    void resolve_slots() {
        const auto copper = [&](const std::string& name) {
            const auto it = layer_index.find(name);
            return it != layer_index.end() && model.layers[it->second].copper;
        };
        auto& reports = model.report.unsupported;
        for (const auto& slot : slots) {
            auto& p = pending[slot.pending_index];
            const auto span = spans.find(p.layer);
            if (!p.plated || !slot.valid || !slot.located || slot.oval == no_slot ||
                !p.oval_transform_supported || span == spans.end() || !copper(span->second.first) ||
                !copper(span->second.second)) {
                // Bypass via numbering, plating and geometry diagnostics for unsupported slots.
                p.plated = false;
                continue;
            }
            const auto [width, height] = slot.dimensions;
            p.diameter = std::min(width, height);
            p.via.slot_length_dbu = std::abs(width - height);
            if (p.via.slot_length_dbu > 0)
                p.via.slot_angle_rad = std::remainder(p.rotation, 360.) * std::numbers::pi / 180 +
                                       (height > width ? std::numbers::pi / 2 : 0);
            reports[slot.report] = {};
            reports[slot.oval] = {};
            if (slot.xform != no_slot)
                reports[slot.xform] = {};
        }
    }
    bool bounds_point(Bounds& b,
                      const XML_Char** a,
                      const char* x,
                      const char* y,
                      IntegerPoint* converted = nullptr) const {
        std::array<std::int64_t, 2> p{};
        const std::array<const char*, 2> keys{x, y};
        for (std::size_t axis = 0; axis < 2; ++axis) {
            double v = 0;
            if (!finite_number(attr(a, keys[axis]), v)) {
                b.valid = false;
                return false;
            }
            v *= scale();
            // Keep llround within its domain, including double's rounded INT64_MAX.
            if (!std::isfinite(v) || v <= static_cast<double>(INT64_MIN) ||
                v >= static_cast<double>(INT64_MAX)) {
                b.valid = false;
                return false;
            }
            p[axis] = std::llround(v);
        }
        b.add(p);
        if (converted)
            *converted = p;
        return true;
    }
    void metadata_start(const std::string& name, const XML_Char** a, const std::string& parent) {
        if (name == "DictionaryStandard") {
            dormant_dictionary_units = value(a, "units");
            dormant_dictionary_valid = true;
            for (auto p = a; p && *p; p += 2)
                dormant_dictionary_valid &= local(*p) == "units";
        } else if (name == "EntryStandard") {
            auto& primitive = dormant_primitives[value(a, "id")];
            primitive.valid &= dormant_dictionary_valid && parent == "DictionaryStandard";
            primitive.units = dormant_dictionary_units;
            for (auto p = a; p && *p; p += 2)
                primitive.valid &= local(*p) == "id";
        } else if (!standard.empty()) {
            auto& primitive = dormant_primitives[standard];
            ++primitive.shapes;
            primitive.valid &= name == "Circle" && parent == "EntryStandard";
            for (auto p = a; p && *p; p += 2)
                primitive.valid &= local(*p) == "diameter";
        }
        if (name == "PadStackDef") {
            bool valid = true;
            for (auto p = a; p && *p; p += 2)
                valid &= local(*p) == "name";
            dormant_stacks[value(a, "name")] = valid;
        }
        if (side_depth && path.size() > side_depth) {
            auto& side = side_views.back();
            const auto depth = path.size() - side_depth;
            std::set<std::string_view> allowed;
            if (depth == 1 && name == "Outline")
                ++side.outlines;
            else if (depth == 2 && parent == "Outline" && name == "Polygon")
                ++side.polygons;
            else if (depth == 2 && parent == "Outline" && name == "LineDescRef") {
                ++side.descriptions;
                side.line = value(a, "id");
                allowed = {"id"};
            } else if (depth == 3 && parent == "Polygon" &&
                       (name == "PolyBegin" || name == "PolyStepSegment")) {
                allowed = {"x", "y"};
                double x = 0, y = 0;
                side.valid &= finite_number(attr(a, "x"), x) && finite_number(attr(a, "y"), y) &&
                              std::isfinite(x * scale()) && std::isfinite(y * scale()) &&
                              std::abs(x * scale()) < static_cast<double>(Clipper2Lib::MAX_COORD) &&
                              std::abs(y * scale()) < static_cast<double>(Clipper2Lib::MAX_COORD) &&
                              (name == "PolyBegin" ? side.points.empty() : !side.points.empty());
                if (side.valid)
                    side.points.push_back(source_point(a));
            } else
                side.valid = false;
            for (auto p = a; p && *p; p += 2)
                side.valid &= allowed.contains(local(*p));
        }
        if (user_entry_depth && path.size() > user_entry_depth) {
            auto& entry = definition_entries[active_user_entry];
            const auto depth = path.size() - user_entry_depth;
            std::set<std::string_view> allowed;
            if (depth == 1 && name == "UserSpecial")
                ++entry.specials;
            else if (depth == 2 && parent == "UserSpecial" && name == "Circle") {
                ++entry.circles;
                allowed = {"diameter"};
                double diameter = 0;
                entry.valid &= finite_number(attr(a, "diameter"), diameter) && diameter > 0;
            } else if (depth == 3 && parent == "Circle" && name == "LineDesc") {
                ++entry.descriptions;
                allowed = {"lineWidth", "lineEnd", "lineProperty"};
                double width = 0;
                entry.valid &= finite_number(attr(a, "lineWidth"), width) && width >= 0;
                const auto end = value(a, "lineEnd"), property = value(a, "lineProperty");
                entry.valid &=
                    (end.empty() || end == "ROUND") && (property.empty() || property == "SOLID");
            } else if (depth == 3 && parent == "Circle" && name == "FillDesc") {
                ++entry.fills;
                allowed = {"fillProperty"};
                const auto fill = value(a, "fillProperty");
                entry.valid &= fill == "FILL" || fill == "HOLLOW";
            } else
                entry.valid = false;
            for (auto p = a; p && *p; p += 2)
                entry.valid &= allowed.contains(local(*p));
        }
        if (line_entry_depth && path.size() > line_entry_depth) {
            auto& entry = definition_entries[active_line_entry];
            if (path.size() != line_entry_depth + 1 || name != "LineDesc")
                entry.valid = false;
            else {
                ++entry.descriptions;
                double width = 0;
                entry.valid &= finite_number(attr(a, "lineWidth"), width) && width >= 0;
                for (auto p = a; p && *p; p += 2)
                    entry.valid &= local(*p) == "lineWidth" || local(*p) == "lineEnd" ||
                                   local(*p) == "lineProperty";
                const auto end = value(a, "lineEnd"), property = value(a, "lineProperty");
                entry.valid &=
                    (end.empty() || end == "ROUND" || end == "SQUARE" || end == "NONE") &&
                    (property.empty() || property == "SOLID");
            }
        }
        for (auto& pickup : pickup_evidence)
            if (pickup.depth && path.size() > pickup.depth)
                pickup.valid = false;
        for (auto& ref : catalog_references)
            if (ref.depth && path.size() > ref.depth)
                ref.valid = false;
        if (name == "Layer" || name == "Step" || name == "Bom" || name == "Avl")
            ++catalog_counts[name][value(a, "name")];
        if (text_property_slot != no_slot) {
            // Only the new text-only branch is invalidated by child elements.
            model.report.unsupported[text_property_slot].context.clear();
            text_property_slot = no_slot;
        }
        for (auto& d : empty_dictionaries)
            d.empty = false;
        if (!active_dictionaries.empty()) {
            auto& d = definition_dictionaries[active_dictionaries.back()];
            if (path.size() == d.depth + 1 && name != (d.user ? "EntryUser" : "EntryLineDesc"))
                d.valid = false;
        }
        const auto collect_bounds = [&](Bounds& b) {
            if (name == "PolyBegin" || name == "PolyStepSegment" || name == "Location" ||
                name == "Point")
                bounds_point(b, a, "x", "y");
            else if (name == "Line") {
                bounds_point(b, a, "startX", "startY");
                bounds_point(b, a, "endX", "endY");
            } else if (name != "Polygon" && name != "UserSpecial" && name != "Contour" &&
                       name != "LineDescRef" && name != "LineDesc")
                // Curves and unknown coordinate expressions cannot prove the full box.
                b.valid = false;
        };
        for (const auto index : active_bounds) {
            auto& scope = bounds_scopes[index];
            collect_bounds(scope.bounds);
            if (scope.line_depth && name != "LineDesc" && name != "LineDescRef")
                scope.geometry_valid = false;
            if (name == "Polygon") {
                if (scope.polygon_depth)
                    scope.geometry_valid = false;
                scope.polygon_depth = path.size();
                scope.polygon_index = scope.rings.size();
                scope.rings.emplace_back();
            } else if (name == "PolyBegin" || name == "PolyStepSegment") {
                if (!scope.polygon_depth || path.size() != scope.polygon_depth + 1 ||
                    (name == "PolyBegin" ? !scope.rings[scope.polygon_index].empty()
                                         : scope.rings[scope.polygon_index].empty())) {
                    scope.geometry_valid = false;
                } else {
                    IntegerPoint point;
                    Bounds converted;
                    if (bounds_point(converted, a, "x", "y", &point))
                        scope.rings[scope.polygon_index].push_back(point);
                    else
                        scope.geometry_valid = false;
                }
            } else if (name == "Line") {
                IntegerPoint start, end;
                Bounds converted;
                if (scope.polygon_depth ||
                    !bounds_point(converted, a, "startX", "startY", &start) ||
                    !bounds_point(converted, a, "endX", "endY", &end))
                    scope.geometry_valid = false;
                else
                    scope.lines.emplace_back(start, end);
                scope.line_depth = path.size();
            } else if (name == "Location" || name == "Point" ||
                       (scope.polygon_depth && name != "LineDesc" && name != "LineDescRef"))
                scope.geometry_valid = false;
        }
        for (const auto index : active_outline_refs)
            collect_bounds(outline_ref_scopes[index].bounds);
        if (!electrical.empty()) {
            auto& e = electrical.back();
            if (path.size() == e.depth + 1) {
                const auto type = value(a, "type");
                e.valid &=
                    name == "Property" && (type.empty() || type == e.type) &&
                    (!e.conductor || value(a, "unit").empty() || value(a, "unit") == "SIEMENS/M");
            } else if (path.size() > e.depth + 1)
                e.valid = false;
        }
        if (name == "Package")
            ++package_counts[value(a, "name")];
        if (name == "Pin" && parent == "Package") {
            pin = value(a, "number");
            ++pin_counts[{package, pin}];
        }
        if (name == "PadStackDef")
            ++padstack_counts[value(a, "name")];
        if (name == "Location" && parent == "Component" && in_component)
            placed_components.insert(model.components.size() - 1);
        if (name == "PinRef" && pad_path() && in_pad) {
            auto& p = pending.back();
            ++p.pin_refs;
            p.component_ref = value(a, "componentRef");
            p.pin_ref = value(a, "pin");
        }
        if (name == "UserPrimitiveRef" || name == "LineDescRef") {
            const bool user = name == "UserPrimitiveRef";
            auto owner = no_slot;
            if (user && parent == "PadstackPadDef" && !pad_definitions.empty() &&
                path.size() == pad_definitions.back().first + 1)
                owner = pad_definitions.back().second;
            if (!user && !active_outline_refs.empty())
                owner = active_outline_refs.back();
            definition_refs.push_back({value(a, "id"), user, owner});
        }
        const bool side_outline = name == "Outline" && parent == "OtherSideView" &&
                                  path.size() >= 3 && path[path.size() - 3] == "Package";
        if (name == "Profile" && package.empty()) {
            active_bounds.push_back(bounds_scopes.size());
            bounds_scopes.push_back({path.size(), no_slot, BoundsKind::profile, {}});
        }
        if (name == "Outline" && (parent == "Package" || side_outline) && !package.empty()) {
            active_outline_refs.push_back(outline_ref_scopes.size());
            outline_ref_scopes.push_back(
                {path.size(), package, {}, package_points[package].size(), side_outline});
        }
    }
    void annotate_report(std::size_t slot,
                         const std::string& name,
                         const XML_Char** a,
                         const std::string& parent) {
        auto& context = model.report.unsupported[slot].context;
        const auto is = [&](std::initializer_list<std::string_view> names) {
            return std::find(names.begin(), names.end(), name) != names.end();
        };
        if (name == "PinRef" && pad_path()) {
            context = kNetlist;
            if (in_pad)
                pending.back().pin_slots.push_back(slot);
        } else if ((parent == "Content" &&
                    is({"LayerRef", "StepRef", "FunctionMode", "BomRef", "AvlRef"})) ||
                   (name == "StepRef" && parent == "Bom")) {
            // Resolve catalog ownership after all forward declarations have been read.
            context.clear();
            const bool mode = name == "FunctionMode";
            const auto key = mode ? "mode" : "name";
            bool valid = attr(a, key) && !value(a, key).empty();
            for (auto p = a; p && *p; p += 2)
                valid &= local(*p) == key;
            if (mode)
                valid &= value(a, key) == "ASSEMBLY";
            catalog_references.push_back({slot,
                                          path.size(),
                                          mode ? "" : name.substr(0, name.size() - 3),
                                          value(a, key),
                                          valid});
        } else if ((name == "StepRef" && parent == "BomHeader" && path.size() >= 3 &&
                    path[path.size() - 3] == "Bom") ||
                   (is({"BomHeader",
                        "BomItem",
                        "RefDes",
                        "Characteristics",
                        "Textual",
                        "Avl",
                        "AvlHeader",
                        "AvlItem"}) &&
                    (ancestor("Bom") || ancestor("Avl") || name == "Avl")))
            context = kBom;
        else if (is({"Role",
                     "Enterprise",
                     "Person",
                     "FileRevision",
                     "SoftwarePackage",
                     "Certification"}) &&
                 (ancestor("LogisticHeader") || ancestor("HistoryRecord")))
            context = kHeader;
        else if (name == "NonstandardAttribute" && parent == "Step" &&
                 value(a, "name") == "FOOTPRINT_COUNT")
            context = kStepAttr;
        else if (name == "Datum" && parent == "Step") {
            double x = 0, y = 0;
            // Exact origin is the contract here; do not round a sub-dbu displacement to zero.
            if (finite_number(attr(a, "x"), x) && finite_number(attr(a, "y"), y) && x == 0 &&
                y == 0 && x * units_to_m == 0 && y * units_to_m == 0)
                context = kDatum;
        } else if (name == "Property" && parent == "General" && path.size() >= 3 &&
                   path[path.size() - 3] == "Spec" && material_general_depth == path.size() - 1 &&
                   !value(a, "name").empty() && value(a, "name") != "PLATING_THICKNESS" &&
                   !(attr(a, "value") && attr(a, "unit")))
            context = kSpecText;
        else if (name == "Property" && parent == "General" && path.size() >= 3 &&
                 path[path.size() - 3] == "Spec" && material_general_depth == path.size() - 1) {
            bool valid = true;
            for (auto p = a; p && *p; p += 2)
                valid &= std::string_view(*p) == "text";
            auto text = value(a, "text");
            for (auto& c : text) {
                if (c >= '0' && c <= '9')
                    valid = false;
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            }
            for (const auto keyword : {"conduct",
                                       "thermal",
                                       "cte",
                                       "expansion",
                                       "modulus",
                                       "young",
                                       "poisson",
                                       "heat",
                                       "density",
                                       "thick"})
                valid &= text.find(keyword) == std::string::npos;
            if (valid) {
                context = kSpecText;
                text_property_slot = slot;
                text_property_depth = path.size();
            }
        }

        if ((name == "Dielectric" || name == "Conductor") && parent == "Spec") {
            const auto type = value(a, "type");
            const bool conductor = name == "Conductor";
            electrical.push_back({path.size(),
                                  type,
                                  conductor,
                                  conductor
                                      ? type == "CONDUCTIVITY"
                                      : type == "DIELECTRIC_CONSTANT" || type == "LOSS_TANGENT",
                                  {slot}});
        } else if (name == "Property" && !electrical.empty() &&
                   path.size() == electrical.back().depth + 1)
            electrical.back().slots.push_back(slot);
        if (name == "DictionaryColor" || name == "DictionaryFillDesc")
            empty_dictionaries.push_back({path.size(), slot});
        if (name == "Features") {
            const auto layer = layer_defs.find(current_layer);
            if (layer != layer_defs.end()) {
                const auto function = uppercase(layer->second.first);
                if (function == "COURTYARD")
                    context = kDocLayer;
                if (function == "BOARD_OUTLINE") {
                    active_bounds.push_back(bounds_scopes.size());
                    bounds_scopes.push_back({path.size(), slot, BoundsKind::features, {}});
                }
            }
        }
        if (name == "PadstackPadDef" && parent == "PadStackDef" && !padstack.empty()) {
            definitions.push_back({slot, DefinitionKind::padstack, padstack, {}});
            pad_definitions.emplace_back(path.size(), slot);
        }
        if (name == "StandardPrimitiveRef") {
            if (parent == "Pin" && path.size() >= 3 && path[path.size() - 3] == "Package")
                definitions.push_back({slot, DefinitionKind::pin, package, pin});
            else if (parent == "PadstackPadDef" && !pad_definitions.empty() &&
                     path.size() == pad_definitions.back().first + 1)
                definitions.push_back({slot, DefinitionKind::padstack, padstack, {}});
        }
        if ((name == "PickupPoint" || name == "OtherSideView") && parent == "Package")
            definitions.push_back({slot, DefinitionKind::placement, package, {}});
        if (name == "OtherSideView" && parent == "Package") {
            side_views.push_back({slot, path.size(), package, {}, {}, 0, 0, 0, !a || !*a});
            side_depth = path.size();
        }
        if (name == "PickupPoint" && parent == "Package") {
            double x = 0, y = 0;
            bool valid = finite_number(attr(a, "x"), x) && finite_number(attr(a, "y"), y) &&
                         std::isfinite(x * units_to_m) && std::isfinite(y * units_to_m);
            for (auto p = a; p && *p; p += 2)
                valid &= local(*p) == "x" || local(*p) == "y";
            pickup_evidence.push_back({slot, path.size(), package, valid});
        }
        if (name == "DictionaryUser" || name == "DictionaryLineDesc") {
            active_dictionaries.push_back(definition_dictionaries.size());
            definition_dictionaries.push_back(
                {path.size(), slot, name == "DictionaryUser", true, {}});
            definition_dictionaries.back().units = value(a, "units");
            for (auto p = a; p && *p; p += 2)
                definition_dictionaries.back().valid &= local(*p) == "units";
        }
        if (name == "EntryUser" || name == "EntryLineDesc") {
            const bool user = name == "EntryUser";
            const auto index = definition_entries.size();
            definition_entries.push_back({slot, value(a, "id"), user, false});
            for (auto p = a; p && *p; p += 2)
                definition_entries.back().valid &= local(*p) == "id";
            if (user) {
                active_user_entry = index;
                user_entry_depth = path.size();
            }
            if (!user) {
                active_line_entry = index;
                line_entry_depth = path.size();
                for (auto p = a; p && *p; p += 2)
                    definition_entries.back().valid &= local(*p) == "id";
            }
            if (!active_dictionaries.empty()) {
                auto& d = definition_dictionaries[active_dictionaries.back()];
                if (user == d.user && path.size() == d.depth + 1) {
                    d.entries.push_back(index);
                    definition_entries.back().owned = true;
                }
            }
        }
    }
    void metadata_end() {
        if (side_depth == path.size())
            side_depth = 0;
        if (path.size() == user_entry_depth)
            user_entry_depth = 0;
        if (path.size() == line_entry_depth)
            line_entry_depth = 0;
        for (auto& pickup : pickup_evidence)
            if (pickup.depth == path.size())
                pickup.depth = 0;
        for (auto& ref : catalog_references)
            if (ref.depth == path.size())
                ref.depth = 0;
        if (path.size() == text_property_depth)
            text_property_slot = no_slot;
        if (!electrical.empty() && path.size() == electrical.back().depth) {
            const auto& e = electrical.back();
            if (e.valid && e.slots.size() > 1)
                for (const auto slot : e.slots)
                    model.report.unsupported[slot].context = kElectrical;
            electrical.pop_back();
        }
        if (!empty_dictionaries.empty() && path.size() == empty_dictionaries.back().depth) {
            const auto& d = empty_dictionaries.back();
            if (d.empty)
                model.report.unsupported[d.slot].context = kEmptyDict;
            empty_dictionaries.pop_back();
        }
        for (const auto index : active_bounds) {
            auto& scope = bounds_scopes[index];
            if (path.size() == scope.polygon_depth)
                scope.polygon_depth = 0;
            if (path.size() == scope.line_depth)
                scope.line_depth = 0;
        }
        if (!active_bounds.empty() && path.size() == bounds_scopes[active_bounds.back()].depth)
            active_bounds.pop_back();
        if (!active_outline_refs.empty() &&
            path.size() == outline_ref_scopes[active_outline_refs.back()].depth) {
            auto& outline = outline_ref_scopes[active_outline_refs.back()];
            outline.bounds.valid &=
                outline.side_outline
                    ? !side_views.empty() && side_views.back().points.size() >= 4
                    : package_points[outline.owner].size() >= outline.read_points + 3;
            active_outline_refs.pop_back();
        }
        if (!active_dictionaries.empty() &&
            path.size() == definition_dictionaries[active_dictionaries.back()].depth)
            active_dictionaries.pop_back();
        if (!pad_definitions.empty() && path.size() == pad_definitions.back().first)
            pad_definitions.pop_back();
        if (path.back() == "Pin")
            pin.clear();
    }
    // Differences span 65 signed bits; products can require all 128 unsigned bits.
    // Compare sign and magnitude separately, never subtracting signed products.
    static bool
    between_collinear(const IntegerPoint& a, const IntegerPoint& b, const IntegerPoint& c) {
        const auto difference = [](std::int64_t x, std::int64_t y) {
            return static_cast<__int128_t>(x) - static_cast<__int128_t>(y);
        };
        const auto product = [](__int128_t x, __int128_t y) {
            const auto magnitude = [](__int128_t v) {
                return static_cast<__uint128_t>(v < 0 ? -v : v);
            };
            const auto m = magnitude(x) * magnitude(y);
            return std::pair{m != 0 && ((x < 0) != (y < 0)), m};
        };
        if (product(difference(b[0], a[0]), difference(c[1], a[1])) !=
            product(difference(b[1], a[1]), difference(c[0], a[0])))
            return false;
        for (std::size_t axis = 0; axis < 2; ++axis)
            if (std::min(a[axis], c[axis]) < b[axis] && b[axis] < std::max(a[axis], c[axis]))
                return true;
        return false;
    }
    static Ring normalize_ring(const Ring& source) {
        Ring ring;
        for (const auto& point : source)
            if (ring.empty() || ring.back() != point)
                ring.push_back(point);
        while (ring.size() > 1 && ring.front() == ring.back())
            ring.pop_back();
        const auto n = ring.size();
        if (n < 3)
            return {};
        std::vector<std::size_t> previous(n), next(n), queue;
        std::vector<bool> removed(n, false);
        for (std::size_t i = 0; i < n; ++i) {
            previous[i] = (i + n - 1) % n;
            next[i] = (i + 1) % n;
            queue.push_back(i);
        }
        auto remaining = n;
        for (std::size_t head = 0; head < queue.size() && remaining >= 3; ++head) {
            const auto i = queue[head];
            if (removed[i])
                continue;
            const auto p = previous[i], q = next[i];
            if (between_collinear(ring[p], ring[i], ring[q])) {
                removed[i] = true;
                --remaining;
                next[p] = q;
                previous[q] = p;
                queue.push_back(p);
                queue.push_back(q);
            }
        }
        if (remaining < 3)
            return {};
        Ring result;
        std::set<IntegerPoint> unique;
        for (std::size_t i = 0; i < n; ++i)
            if (!removed[i]) {
                if (!unique.insert(ring[i]).second)
                    return {};
                result.push_back(ring[i]);
            }
        std::rotate(result.begin(), std::min_element(result.begin(), result.end()), result.end());
        Ring reverse{result.front()};
        reverse.insert(reverse.end(), result.rbegin(), result.rend() - 1);
        return std::min(result, reverse);
    }
    static Ring line_ring(const std::vector<Endpoints>& lines) {
        std::map<IntegerPoint, std::vector<IntegerPoint>> adjacency;
        std::set<Endpoints> edges;
        for (const auto& [a, b] : lines) {
            if (a == b || !edges.emplace(std::min(a, b), std::max(a, b)).second)
                return {};
            adjacency[a].push_back(b);
            adjacency[b].push_back(a);
        }
        if (adjacency.empty() || adjacency.size() != lines.size())
            return {};
        for (const auto& [point, neighbors] : adjacency)
            if (neighbors.size() != 2)
                return {};
        const auto start = adjacency.begin()->first;
        auto current = start, previous = start;
        Ring ring;
        do {
            if (ring.size() >= lines.size())
                return {};
            ring.push_back(current);
            const auto& neighbors = adjacency.at(current);
            const auto next = neighbors[0] == previous ? neighbors[1] : neighbors[0];
            previous = current;
            current = next;
        } while (current != start);
        return ring.size() == lines.size() ? normalize_ring(ring) : Ring{};
    }
    static bool equivalent_ring(const BoundsScope& scope, const Ring& modeled, bool profile) {
        if (!scope.geometry_valid || modeled.empty())
            return false;
        if (scope.rings.size() == 1 && scope.lines.empty())
            return normalize_ring(scope.rings.front()) == modeled;
        return !profile && scope.rings.empty() && line_ring(scope.lines) == modeled;
    }
    void resolve_metadata() {
        auto& reports = model.report.unsupported;
        const auto mark = [&](std::size_t slot, const char* context) {
            reports[slot].context = context;
        };
        for (const auto& ref : catalog_references)
            if (ref.valid && (ref.kind.empty() || catalog_counts[ref.kind][ref.target] == 1))
                mark(ref.slot, kContent);
        Bounds profile;
        for (const auto& p : model.outline.points)
            profile.add(p);
        const auto modeled = normalize_ring(model.outline.points);
        bool profile_read = false;
        for (const auto& b : bounds_scopes)
            if (b.kind == BoundsKind::profile && b.bounds.area() && b.bounds.same(profile) &&
                equivalent_ring(b, modeled, true))
                profile_read = true;
        for (const auto& b : bounds_scopes)
            if (b.kind == BoundsKind::features && profile_read && profile.area() &&
                b.bounds.area() && b.bounds.same(profile) && equivalent_ring(b, modeled, false))
                mark(b.slot, kOutlineDoc);

        std::map<std::string, std::size_t> component_counts, component_packages;
        std::set<std::string> placed, modeled_padstacks;
        std::set<std::pair<std::string, std::string>> modeled_pins;
        for (std::size_t i = 0; i < model.components.size(); ++i) {
            const auto& c = model.components[i];
            ++component_counts[c.id];
            component_packages[c.id] = i;
        }
        for (const auto i : placed_components) {
            const auto& c = model.components[i];
            if (!c.package.empty() && package_counts[c.package] == 1 && component_counts[c.id] == 1)
                placed.insert(c.package);
        }
        for (const auto& use : circle_uses) {
            const auto layer = layer_index.find(use.layer);
            if (!use.modeled || use.pad == no_slot || layer == layer_index.end() ||
                !model.layers[layer->second].copper)
                continue;
            const auto& p = pending[use.pad];
            if (!p.via.padstack.empty() && padstack_counts[p.via.padstack] == 1)
                modeled_padstacks.insert(p.via.padstack);
            if (p.pin_refs != 1 || p.component_ref.empty() || p.pin_ref.empty() ||
                component_counts[p.component_ref] != 1)
                continue;
            const auto& c = model.components[component_packages.at(p.component_ref)];
            if (package_counts[c.package] == 1 && pin_counts[{c.package, p.pin_ref}] == 1)
                modeled_pins.emplace(c.package, p.pin_ref);
        }
        std::set<std::size_t> instanced;
        for (const auto& d : definitions) {
            const bool hit = d.kind == DefinitionKind::pin ? modeled_pins.contains({d.owner, d.pin})
                             : d.kind == DefinitionKind::padstack
                                 ? modeled_padstacks.contains(d.owner)
                                 : placed.contains(d.owner);
            if (hit) {
                if (!reports[d.slot].context.starts_with("padstack-") &&
                    reports[d.slot].context != "uninstantiated-padstack-layer") {
                    mark(d.slot, kInstanced);
                    instanced.insert(d.slot);
                }
            }
        }
        std::map<std::string, std::size_t> pickup_counts;
        for (const auto& pickup : pickup_evidence)
            ++pickup_counts[pickup.owner];
        // IPC-2581C 8.2.3.6: handling location of a placed package, no thermal volume.
        // Keep the source report for the production caller's descriptive evidence ledger.
        for (const auto& pickup : pickup_evidence) {
            reports[pickup.slot].context.clear();
            if (pickup.valid && pickup_counts[pickup.owner] == 1 && placed.contains(pickup.owner))
                mark(pickup.slot, "pickup-point");
        }
        std::map<std::string, std::size_t> side_counts;
        for (const auto& side : side_views)
            ++side_counts[side.owner];
        for (auto& side : side_views) {
            side.valid &= side_counts[side.owner] == 1 && side.outlines == 1 &&
                          side.polygons == 1 && side.descriptions == 1 &&
                          placed.contains(side.owner) && package_counts[side.owner] == 1 &&
                          side.points.size() >= 4 && line_widths.contains(side.line) &&
                          !duplicate_ids.contains(side.line);
            // Strictly convex, closed linear outlines only. Curves, self intersections,
            // degenerate edges and ambiguous structures remain unsupported.
            int orientation = 0;
            for (std::size_t ci = 0; ci < model.components.size(); ++ci)
                if (model.components[ci].package == side.owner) {
                    const auto& placement = component_placements[ci];
                    side.valid &=
                        placement.valid && placement.locations == 1 && placement.transforms <= 1;
                }
            if (side.valid) {
                for (std::size_t axis = 0; axis < 2; ++axis)
                    side.valid &=
                        std::abs(side.points.front()[axis] - side.points.back()[axis]) <= 1e-8;
                const auto n = side.points.size() - 1;
                for (std::size_t i = 0; i < n; ++i) {
                    const auto& a = side.points[i];
                    const auto& b = side.points[(i + 1) % n];
                    const auto& c = side.points[(i + 2) % n];
                    const long double cross =
                        (static_cast<long double>(b[0]) - a[0]) * (c[1] - b[1]) -
                        (static_cast<long double>(b[1]) - a[1]) * (c[0] - b[0]);
                    const int sign = cross > 0 ? 1 : cross < 0 ? -1 : 0;
                    side.valid &= sign != 0 && (!orientation || sign == orientation);
                    orientation = sign;
                    for (std::size_t j = 0; j < n; ++j) {
                        const auto& p = side.points[j];
                        const long double side_cross =
                            (static_cast<long double>(b[0]) - a[0]) * (p[1] - a[1]) -
                            (static_cast<long double>(b[1]) - a[1]) * (p[0] - a[0]);
                        side.valid &= sign > 0 ? side_cross >= 0 : side_cross <= 0;
                    }
                }
                for (const auto& entry : definition_entries)
                    if (!entry.user && entry.id == side.line)
                        side.valid &= entry.valid && entry.descriptions == 1;
                for (const auto& dictionary : definition_dictionaries)
                    if (!dictionary.user)
                        side.valid &=
                            dictionary.valid &&
                            (dictionary.units.empty() ||
                             (dictionary.units == "MILLIMETER" &&
                              std::abs(units_to_m - 1e-3) < 1e-15) ||
                             (dictionary.units == "MICRON" &&
                              std::abs(units_to_m - 1e-6) < 1e-15) ||
                             (dictionary.units == "INCH" && std::abs(units_to_m - 0.0254) < 1e-15));
            }
            if (side.valid) {
                mark(side.slot, "modeled-other-side-outline");
                auto evidence = reports[side.slot];
                evidence.code = "IMPORT_COMPONENT_VIEW";
                std::ostringstream context;
                context << "owner=" << side.owner << "; points=" << side.points.size()
                        << "; width_m=" << line_widths.at(side.line) * units_to_m
                        << "; evidence=IPC-2581C-8.2.3.6.6; placement-transform-once";
                evidence.context = context.str();
                model.report.geometry_checks.push_back(std::move(evidence));
            }
        }
        using EntryKey = std::pair<bool, std::string>;
        std::map<EntryKey, std::size_t> entry_counts;
        for (const auto& e : definition_entries)
            ++entry_counts[{e.user, e.id}];
        // Each reference contributes once; one outside/ambiguous owner poisons its entry.
        std::map<EntryKey, bool> refs;
        for (const auto& r : definition_refs) {
            bool valid = false;
            if (r.owner != no_slot) {
                if (r.user)
                    // Geometry resolution clears the original slot only after all
                    // instances are consumed. Metadata's instanced label is not proof.
                    valid = reports[r.owner].element.empty();
                else {
                    const auto& b = outline_ref_scopes[r.owner];
                    valid = b.bounds.area() && package_counts[b.owner] == 1 &&
                            (!b.side_outline || placed.contains(b.owner));
                }
            }
            const auto [it, inserted] = refs.emplace(EntryKey{r.user, r.id}, valid);
            if (!inserted)
                it->second &= valid;
        }
        std::vector<bool> qualified(definition_entries.size());
        for (std::size_t i = 0; i < definition_entries.size(); ++i) {
            const auto& e = definition_entries[i];
            const EntryKey key{e.user, e.id};
            const auto r = refs.find(key);
            qualified[i] = e.owned && !e.id.empty() && entry_counts[key] == 1 && r != refs.end() &&
                           r->second &&
                           ((e.user && e.valid && e.specials == 1 && e.circles == 1 &&
                             e.descriptions == 1 && e.fills == 1 && user_counts[e.id] == 1 &&
                             user_circles.contains(e.id) && user_circles.at(e.id).valid) ||
                            (!e.user && e.valid && e.descriptions == 1 &&
                             line_widths.contains(e.id) && !duplicate_ids.contains(e.id)));
            if (e.user)
                for (const auto& d : definition_dictionaries)
                    if (std::find(d.entries.begin(), d.entries.end(), i) != d.entries.end())
                        qualified[i] =
                            qualified[i] && d.valid &&
                            (d.units.empty() ||
                             (d.units == "MILLIMETER" && std::abs(units_to_m - 1e-3) < 1e-15) ||
                             (d.units == "MICRON" && std::abs(units_to_m - 1e-6) < 1e-15) ||
                             (d.units == "INCH" && std::abs(units_to_m - 0.0254) < 1e-15));
            if (qualified[i])
                // IPC-2581C 3.5.5: all uses have verified package Outline ownership.
                mark(e.slot, e.user ? "user-geometry-catalog" : "outline-line-catalog");
        }
        for (const auto& d : definition_dictionaries) {
            const double unit = d.units == "MILLIMETER" ? 1e-3
                                : d.units == "MICRON"   ? 1e-6
                                : d.units == "INCH"     ? 0.0254
                                                        : 0;
            const bool units_match =
                d.units.empty() || (unit > 0 && std::abs(unit - units_to_m) < 1e-15);
            if (d.valid && units_match && !d.entries.empty() &&
                std::all_of(
                    d.entries.begin(), d.entries.end(), [&](auto i) { return qualified[i]; }))
                mark(d.slot, d.user ? "user-geometry-catalog" : "outline-line-catalog");
        }
    }
    void draw_trace(Trace& t, Clipper2Lib::EndType end = Clipper2Lib::EndType::Round) {
        auto li = layer_index.find(t.layer);
        if (li == layer_index.end() || skipped(t.layer))
            return;
        std::string problem;
        if (!t.inline_width && !t.ref.empty()) {
            auto w = line_widths.find(t.ref);
            if (w == line_widths.end()) {
                if (missing_ids.insert(t.ref).second)
                    problem = "LineDescMissing:" + t.ref;
            } else
                t.width = w->second;
        }
        if (t.width <= 0) {
            if ((t.inline_width || t.ref.empty() || line_widths.count(t.ref)) &&
                missing_layers.insert(t.layer).second)
                problem = "LineWidthMissing:" + t.layer;
            if (!problem.empty())
                model.report.unsupported[t.slot] = {"IMPORT_UNSUPPORTED_ELEMENT", problem, t.line};
            return;
        }
        const auto style = uppercase(t.end);
        if (!t.arc && style == "SQUARE")
            end = Clipper2Lib::EndType::Square;
        else if (!t.arc && style == "FLAT")
            end = Clipper2Lib::EndType::Butt;
        else if (!style.empty() && style != "ROUND" && end_layers.insert(t.layer).second)
            model.report.unsupported[t.slot] = {"IMPORT_UNSUPPORTED_ELEMENT",
                                                "LineEndUnsupported:" + t.layer + ":" + t.end,
                                                t.line};
        Clipper2Lib::ClipperOffset offset;
        // A collapsed ROUND line is a disk; keep its discretization error below 1e-3.
        if (t.path.size() == 2 && t.path.front() == t.path.back())
            offset.ArcTolerance(0.01);
        offset.AddPath(t.path, Clipper2Lib::JoinType::Round, end);
        Clipper2Lib::Paths64 inflated;
        offset.Execute(t.width * t.unit / 2e-6, inflated);
        auto& dst = model.layers[li->second].polygons;
        for (const auto& path : inflated) {
            Polygon polygon;
            for (const auto& p : path)
                polygon.points.push_back({p.x, p.y});
            if (polygon.points.size() >= 3)
                dst.push_back(std::move(polygon));
        }
        model.layers[li->second].copper = true;
    }
    Polygon* active = nullptr;
    std::vector<double> x_values;
    std::string failure;
    XML_Parser parser = nullptr;

    static std::string local(const char* n) {
        std::string_view s(n);
        auto p = s.rfind(':');
        return std::string(p == s.npos ? s : s.substr(p + 1));
    }
    static const char* attr(const XML_Char** a, const char* key) {
        for (std::size_t i = 0; a && a[i]; i += 2)
            if (local(a[i]) == key)
                return a[i + 1];
        return nullptr;
    }
    static double number(const char* s, double fallback = 0) {
        if (!s)
            return fallback;
        char* end = nullptr;
        const double v = std::strtod(s, &end);
        return end && *end == '\0' && std::isfinite(v) ? v : fallback;
    }
    std::uint64_t line_number() const {
#if XML_MAJOR_VERSION > 2 || (XML_MAJOR_VERSION == 2 && XML_MINOR_VERSION >= 10)
        return XML_GetCurrentLineNumber64(parser);
#else
        return static_cast<std::uint64_t>(XML_GetCurrentLineNumber(parser));
#endif
    }
    void start(const char* raw, const XML_Char** a) {
        const auto name = local(raw);
        path.push_back(name);
        if (name == "StandardPrimitiveRef" && in_pad)
            pending.back().artwork = true;
        const auto parent = path.size() > 1 ? path[path.size() - 2] : std::string{};
        metadata_start(name, a, parent);
        if (name == "Set" && parent == "LayerFeature") {
            set_net = value(a, "net");
            set_geometry = value(a, "geometry");
        }
        if (name == "Pin" && parent == "Package") {
            PadDefinitionGeometry definition;
            definition.owner = package;
            definition.pin_name = value(a, "number");
            definition.pin_definition = true;
            definition.slot = no_slot;
            pin_geometry_index = pad_geometry_definitions.size();
            pad_geometry_definitions.push_back(std::move(definition));
            pin_geometry_depth = path.size();
        } else if (pin_geometry_depth && path.size() > pin_geometry_depth) {
            auto& definition = pad_geometry_definitions[pin_geometry_index];
            if (path.size() != pin_geometry_depth + 1)
                definition.valid = false;
            if (name == "Location") {
                double x = 0, y = 0;
                definition.valid &=
                    finite_number(attr(a, "x"), x) && finite_number(attr(a, "y"), y);
                definition.local.via.position = source_point(a);
                definition.local.source_center_m = {x * units_to_m, y * units_to_m};
            } else if (name == "Xform") {
                read_transform(a, definition.local);
                return;
            } else if (name == "StandardPrimitiveRef") {
                ++definition.references;
                definition.primitive = value(a, "id");
                definition.primitive_slot = model.report.unsupported.size();
                model.report.unsupported.push_back(
                    {"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
                annotate_report(definition.primitive_slot, name, a, parent);
                return;
            } else
                definition.valid = false;
        }
        if (name == "PadstackPadDef" && parent == "PadStackDef" && !padstack.empty()) {
            const auto slot = model.report.unsupported.size();
            model.report.unsupported.push_back({"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
            annotate_report(slot, name, a, parent);
            PadDefinitionGeometry definition;
            definition.owner = padstack;
            definition.layer = value(a, "layerRef");
            definition.slot = slot;
            const auto use = value(a, "padUse");
            definition.valid = use.empty() || use == "REGULAR";
            for (auto p = a; p && *p; p += 2)
                definition.catalog_valid &=
                    local(*p) == "layerRef" || local(*p) == "padUse" || local(*p) == "comment";
            pad_geometry_definitions.push_back(std::move(definition));
            pad_geometry_depth = path.size();
            return;
        }
        if (pad_geometry_depth && path.size() > pad_geometry_depth) {
            auto& definition = pad_geometry_definitions.back();
            if (path.size() != pad_geometry_depth + 1)
                definition.valid = false;
            if (name == "Location") {
                ++definition.locations;
                double x = 0, y = 0;
                definition.valid &=
                    finite_number(attr(a, "x"), x) && finite_number(attr(a, "y"), y);
                definition.catalog_valid &=
                    std::isfinite(x * units_to_m) && std::isfinite(y * units_to_m);
                for (auto p = a; p && *p; p += 2)
                    definition.catalog_valid &= local(*p) == "x" || local(*p) == "y";
                definition.local.via.position = source_point(a);
                return;
            }
            if (name == "Xform") {
                ++definition.transforms;
                for (auto p = a; p && *p; p += 2)
                    definition.catalog_valid &= local(*p) == "rotation" || local(*p) == "mirror" ||
                                                local(*p) == "scaleFactor";
                read_transform(a, definition.local);
                return;
            }
            if ((name == "StandardPrimitiveRef" || name == "UserPrimitiveRef") &&
                path.size() == pad_geometry_depth + 1) {
                ++definition.references;
                definition.primitive = value(a, "id");
                definition.user = name == "UserPrimitiveRef";
                for (auto p = a; p && *p; p += 2)
                    definition.catalog_valid &= local(*p) == "id";
                if (!definition.user) {
                    definition.primitive_slot = model.report.unsupported.size();
                    model.report.unsupported.push_back(
                        {"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
                }
                return;
            }
            definition.valid = false;
        }
        // Continue through normal dispatch so unsupported slots keep the exact source reports.
        if (slot_depth || (name == "SlotCavity" && !current_layer.empty() && !in_hole && !in_pad &&
                           !in_component && ancestor("LayerFeature")))
            track_slot(name, a);
        if (name == "DictionaryUser")
            dictionary_user_depth = path.size();
        if (name == "EntryLineDesc")
            line_entry = value(a, "id");
        if (name == "EntryUser" && dictionary_user_depth) {
            entry_user_depth = path.size();
            user_id = value(a, "id");
            ++user_counts[user_id];
        }
        if (entry_user_depth && name != "EntryUser") {
            auto& d = user_circles[user_id];
            if (name == "Circle") {
                ++d.circles;
                d.valid &= finite_number(attr(a, "diameter"), d.diameter) && d.diameter > 0;
            } else if (name == "LineDesc") {
                d.valid &= finite_number(attr(a, "lineWidth"), d.width) && d.width >= 0;
            } else if (name == "LineDescRef") {
                d.line_ref = value(a, "id");
                d.valid &= !d.line_ref.empty();
            } else if (name == "FillDesc") {
                const auto fill = value(a, "fillProperty");
                d.hollow = fill == "HOLLOW";
                d.valid &= d.hollow || fill == "FILL";
            } else if (name != "UserSpecial")
                d.valid = false;
        }
        if (name == "UserPrimitiveRef" && in_pad) {
            const auto slot = model.report.unsupported.size();
            model.report.unsupported.push_back({"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
            user_uses.push_back({value(a, "id"), pending.size() - 1, slot});
            return;
        }
        if (name == "UserSpecial") {
            user_specials.push_back(
                {path.size(), line_number(), entry_user_depth != 0, !current_layer.empty()});
            if (user_specials.back().dictionary || user_specials.back().layer)
                return;
        }
        if (entry_user_depth &&
            (name == "Polygon" || name == "PolyBegin" || name == "PolyStepSegment")) {
            // Dictionary shapes are definitions, never board, layer or package geometry.
            if (!user_specials.empty()) {
                auto& user = user_specials.back();
                if (user.dictionary && !user.reported) {
                    model.report.unsupported.push_back(
                        {"IMPORT_UNSUPPORTED_ELEMENT", "UserSpecial", user.line});
                    user.reported = true;
                }
            }
            return;
        }
        if (!user_specials.empty()) {
            const auto& user = user_specials.back();
            if (name == "Contour" && path.size() == user.depth + 1 &&
                (user.dictionary || user.layer))
                return;
            if (user.dictionary && (name == "Circle" || name == "LineDesc" || name == "FillDesc"))
                return;
        }
        if (name == "UserPrimitiveRef" && parent == "PadstackPadDef")
            return;
        const bool material_property = name == "Property" && !spec.empty() &&
                                       material_general_depth && materials[spec].empty() &&
                                       !value(a, "text").empty();
        if (material_property)
            materials[spec] = value(a, "text");
        if (name == "Package") {
            package = value(a, "name");
            packages[package] = Component{};
            package_points[package].clear();
            package_pins[package].clear();
        } else if (name == "Component") {
            model.components.emplace_back();
            component_origins.push_back({});
            component_placements.emplace_back();
            auto& c = model.components.back();
            c.id = value(a, "refDes");
            c.package = value(a, "packageRef");
            in_component = true;
        } else if (name == "Pin" && !package.empty()) {
            packages[package].pads.push_back({value(a, "number"), {}});
            package_pins[package].push_back({});
        } else if (name == "Xform" && in_component) {
            auto& c = model.components.back();
            auto& placement = component_placements.back();
            ++placement.transforms;
            Pending transform;
            read_transform(a, transform);
            placement.valid &= transform.oval_transform_supported;
            for (auto p = a; p && *p; p += 2)
                placement.valid &=
                    local(*p) == "rotation" || local(*p) == "mirror" || local(*p) == "scaleFactor";
            c.rotation_degrees = transform.rotation;
            c.mirror = transform.mirror;
        } else if (name == "Location" && in_component) {
            auto& placement = component_placements.back();
            ++placement.locations;
            double x = 0, y = 0;
            placement.valid &=
                finite_number(attr(a, "x"), x) && finite_number(attr(a, "y"), y) &&
                std::isfinite(x * scale()) && std::isfinite(y * scale()) &&
                std::abs(x * scale()) < static_cast<double>(Clipper2Lib::MAX_COORD) &&
                std::abs(y * scale()) < static_cast<double>(Clipper2Lib::MAX_COORD);
            for (auto p = a; p && *p; p += 2)
                placement.valid &= local(*p) == "x" || local(*p) == "y";
            model.components.back().position = point(a);
            component_origins.back() = source_point(a);
        } else if (name == "Location" && parent == "Pin" && !package.empty()) {
            packages[package].pads.back().position = point(a);
            package_pins[package].back() = source_point(a);
        } else if (name == "PadStackDef") {
            padstack = value(a, "name");
        } else if (name == "PadstackHoleDef") {
            holes[padstack] = {number(attr(a, "diameter")) * scale(),
                               value(a, "platingStatus") != "NONPLATED"};
        } else if (name == "Hole" || name == "Pad") {
            Pending p;
            p.layer = current_layer;
            p.net = set_net;
            p.source_geometry = set_geometry;
            p.via.id = value(a, "name");
            p.via.net = p.net;
            p.via.source_line = line_number();
            p.via.padstack = value(a, "padstackDefRef");
            p.via.position = source_point(a);
            p.source_center_m = {number(attr(a, "x")) * units_to_m,
                                 number(attr(a, "y")) * units_to_m};
            p.diameter = number(attr(a, "diameter")) * scale();
            p.plated = value(a, "platingStatus") != "NONPLATED";
            pending.push_back(p);
            in_hole = name == "Hole";
            in_pad = name == "Pad";
        } else if (name == "Xform" && parent == "Pad" && in_pad) {
            read_transform(a, pending.back());
        } else if (name == "Location" && in_pad) {
            ++pending.back().locations;
            double x = 0, y = 0;
            pending.back().location_valid &=
                finite_number(attr(a, "x"), x) && finite_number(attr(a, "y"), y);
            pending.back().via.position = source_point(a);
            pending.back().source_center_m = {number(attr(a, "x")) * units_to_m,
                                              number(attr(a, "y")) * units_to_m};
        } else if (name == "Span") {
            spans[definition_layer] = {value(a, "fromLayer"), value(a, "toLayer")};
        } else if (name == "Spec") {
            spec = value(a, "name");
        } else if (name == "General" && !spec.empty() && value(a, "type") == "MATERIAL") {
            material_general_depth = path.size();
        } else if (name == "Property" && !spec.empty() && value(a, "name") == "PLATING_THICKNESS") {
            double unit = units_to_m;
            auto u = value(a, "unit");
            if (u == "MICRON")
                unit = 1e-6;
            else if (u == "INCH")
                unit = 0.0254;
            else if (u == "MILLIMETER")
                unit = 1e-3;
            plating_m[spec] = number(attr(a, "value")) * unit;
            plating[spec] = plating_m[spec] / model.dbu_m;
        } else if (name == "SpecRef") {
            if (in_hole)
                pending.back().spec = value(a, "id");
            else if (parent == "StackupLayer" && !model.layers.empty())
                stack_specs[model.layers.size() - 1] = value(a, "id");
            else if (parent == "Layer")
                layer_specs[definition_layer] = value(a, "id");
        } else if (name == "StackupLayer") {
            EcadLayer l;
            const char* ref = attr(a, "layerOrGroupRef");
            l.name = ref ? ref : "layer" + std::to_string(model.layers.size());
            ++stack_layer_counts[l.name];
            l.material = attr(a, "matDes") ? attr(a, "matDes") : "";
            if (attr(a, "matDes"))
                explicit_materials.insert(model.layers.size());
            if (auto def = layer_defs.find(l.name); def != layer_defs.end()) {
                l.function = def->second.first;
                l.copper = def->second.second;
            }
            l.thickness_m = number(attr(a, "thickness"));
            l.thickness_m *= units_to_m;
            l.copper = l.copper || l.function.find("SIGNAL") != std::string::npos ||
                       l.function.find("PLANE") != std::string::npos;
            const auto index = model.layers.size();
            double source_thickness = 0;
            if (finite_number(attr(a, "thickness"), source_thickness) && source_thickness == 0)
                explicit_zero_thickness[index] = line_number();
            layer_index[l.name] = index;
            model.layers.push_back(std::move(l));
            current_layer.clear();
        } else if (name == "Layer") {
            definition_layer = value(a, "name");
            const char* n = attr(a, "name");
            const char* f = attr(a, "layerFunction");
            if (n && f)
                layer_defs[n] = {f,
                                 (std::string_view(f).find("SIGNAL") != std::string_view::npos ||
                                  std::string_view(f).find("PLANE") != std::string_view::npos)};
        } else if (name == "CadHeader") {
            const char* unit = attr(a, "units");
            if (unit && std::string_view(unit) == "MICRON")
                units_to_m = 1e-6;
            else if (unit && std::string_view(unit) == "MILLIMETER")
                units_to_m = 1e-3;
            else if (unit && std::string_view(unit) == "INCH")
                units_to_m = 0.0254;
        } else if (name == "Profile") {
            active = package.empty() ? &model.outline : &packages[package].outline;
        } else if (name == "LayerFeature") {
            const char* n = attr(a, "layerRef");
            current_layer = n ? n : "";
            auto it = layer_index.find(current_layer);
            const auto def = layer_defs.find(current_layer);
            if (it != layer_index.end() && def != layer_defs.end() &&
                classify(def->second.first) == Kind::copper)
                model.layers[it->second].copper = true;
        } else if (name == "Polygon") {
            active = nullptr;
            auto it = layer_index.find(current_layer);
            if (!package.empty()) {
                if (!side_depth)
                    active = &packages[package].outline;
            } else if (it != layer_index.end() && !skipped(current_layer)) {
                model.layers[it->second].copper = true;
                model.layers[it->second].polygons.emplace_back();
                active = &model.layers[it->second].polygons.back();
            } else if (current_layer.empty() &&
                       (!model.outline.points.empty() || parent == "Profile"))
                active = &model.outline;
        } else if (name == "DictionaryStandard") {
            standard_dictionaries.push_back({path.size(), model.report.unsupported.size()});
            model.report.unsupported.push_back({"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
        } else if (name == "EntryStandard") {
            standard_entries.push_back({path.size(), model.report.unsupported.size()});
            if (!standard_dictionaries.empty() &&
                path.size() == standard_dictionaries.back().depth + 1)
                ++standard_dictionaries.back().entries;
            model.report.unsupported.push_back({"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
            standard = value(a, "id");
            if (++standard_id_counts[standard] > 1)
                model.report.unsupported.push_back({"IMPORT_UNSUPPORTED_ELEMENT",
                                                    "StandardPrimitiveDuplicate:" + standard,
                                                    line_number()});
        } else if (name == "Circle" && !standard.empty()) {
            double diameter = 0;
            if (finite_number(attr(a, "diameter"), diameter) && diameter > 0 &&
                std::isfinite(diameter * scale()) && std::isfinite(diameter * units_to_m) &&
                diameter * scale() > 0 && diameter * units_to_m > 0) {
                circles[standard] = diameter * scale();
                circle_diameters_m[standard] = diameter * units_to_m;
                standard_entries.back().consumed = true;
            }
        } else if (name == "Oval" && parent == "EntryStandard" && !standard.empty() &&
                   path.size() >= 3 && path[path.size() - 3] == "DictionaryStandard") {
            oval_ids.insert(standard);
            Oval oval{};
            if (read_oval(a, oval)) {
                ovals[standard] = oval;
                standard_entries.back().consumed = true;
                return;
            }
            model.report.unsupported.push_back({"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
        } else if (name == "RectCenter" && parent == "EntryStandard" && !standard.empty() &&
                   path.size() >= 3 && path[path.size() - 3] == "DictionaryStandard") {
            Oval dimensions{};
            if (read_oval(a, dimensions)) {
                rectangles[standard] = dimensions;
                standard_entries.back().consumed = true;
            } else
                model.report.unsupported.push_back(
                    {"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
        } else if (name == "StandardPrimitiveRef") {
            const auto slot = model.report.unsupported.size();
            model.report.unsupported.push_back({"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
            annotate_report(slot, name, a, parent);
            const bool definition =
                (!package.empty() && std::find(path.begin(), path.end(), "Pin") != path.end()) ||
                std::find(path.begin(), path.end(), "PadstackPadDef") != path.end();
            if (!current_layer.empty() && !definition) {
                const auto id = value(a, "id");
                circle_uses.push_back({id, current_layer, line_number(), slot});
                if (in_pad)
                    circle_uses.back().pad = pending.size() - 1;
                // Preserve the existing requirement that the circle is already defined.
                if (in_pad && circles.count(id))
                    deferred_artwork.push_back({pending.size() - 1,
                                                circle_uses.size() - 1,
                                                circles[id] / 2,
                                                Artwork::Shape::circle,
                                                0,
                                                0,
                                                circle_diameters_m[id] / 2});
                else if (in_pad && rectangles.count(id)) {
                    const auto& rectangle = rectangles.at(id);
                    deferred_artwork.push_back({pending.size() - 1,
                                                circle_uses.size() - 1,
                                                0,
                                                Artwork::Shape::rectangle,
                                                rectangle.width,
                                                rectangle.height});
                } else if (in_pad && ovals.count(id)) {
                    const auto& oval = ovals.at(id);
                    deferred_artwork.push_back({pending.size() - 1,
                                                circle_uses.size() - 1,
                                                0,
                                                Artwork::Shape::oval,
                                                oval.width,
                                                oval.height});
                }
            }
        } else if (name == "LineDesc") {
            const char* id = attr(a, "id");
            if (!id && !line_entry.empty())
                id = line_entry.c_str();
            const double width = number(attr(a, "lineWidth"));
            if (id && !line_widths.emplace(id, width).second && duplicate_ids.insert(id).second)
                model.report.unsupported.push_back({"IMPORT_UNSUPPORTED_ELEMENT",
                                                    "LineDescDuplicate:" + std::string(id),
                                                    line_number()});
            if (in_trace) {
                trace.width = width;
                trace.inline_width = true;
                if (attr(a, "lineEnd"))
                    trace.end = value(a, "lineEnd");
            }
        } else if (name == "LineDescRef") {
            if (in_trace)
                trace.ref = value(a, "id");
        } else if (name == "Line" || name == "Arc") {
            trace = Trace{};
            in_trace = true;
            trace.arc = name == "Arc";
            trace.end = value(a, "lineEnd");
            trace.layer = current_layer;
            trace.unit = units_to_m;
            trace.line = line_number();
            trace.slot = model.report.unsupported.size();
            model.report.unsupported.push_back({});
            const double coord_scale = units_to_m / 1e-6;
            trace.path.push_back(
                {static_cast<std::int64_t>(std::llround(number(attr(a, "startX")) * coord_scale)),
                 static_cast<std::int64_t>(std::llround(number(attr(a, "startY")) * coord_scale))});
            if (name == "Line")
                trace.path.push_back(
                    {static_cast<std::int64_t>(std::llround(number(attr(a, "endX")) * coord_scale)),
                     static_cast<std::int64_t>(
                         std::llround(number(attr(a, "endY")) * coord_scale))});
            else {
                const double sx = number(attr(a, "startX")), sy = number(attr(a, "startY")),
                             ex = number(attr(a, "endX")), ey = number(attr(a, "endY"));
                const double cx = number(attr(a, "centerX")), cy = number(attr(a, "centerY")),
                             radius = std::hypot(sx - cx, sy - cy);
                double begin = std::atan2(sy - cy, sx - cx), finish = std::atan2(ey - cy, ex - cx),
                       sweep = finish - begin;
                const char* cw = attr(a, "clockwise");
                if (cw && std::string_view(cw) == "true") {
                    while (sweep >= 0)
                        sweep -= 2 * std::acos(-1.0);
                } else {
                    while (sweep <= 0)
                        sweep += 2 * std::acos(-1.0);
                }
                const double tol = std::max(1e-6, 0.01 * std::max(1.0, std::abs(ey - sy)));
                const double step = radius > tol
                                        ? 2 * std::acos(std::clamp(1 - tol / radius, -1.0, 1.0))
                                        : std::abs(sweep);
                const int count = std::max(
                    1, static_cast<int>(std::ceil(std::abs(sweep) / std::max(step, 1e-6))));
                for (int i = 1; i <= count; ++i) {
                    const double t = begin + sweep * i / count;
                    trace.path.push_back({static_cast<std::int64_t>(std::llround(
                                              (cx + radius * std::cos(t)) * coord_scale)),
                                          static_cast<std::int64_t>(std::llround(
                                              (cy + radius * std::sin(t)) * coord_scale))});
                }
            }
        } else if (name == "PolyBegin" || name == "PolyStepSegment" || name == "Location" ||
                   name == "Point") {
            const char *x = attr(a, "x"), *y = attr(a, "y");
            if (x && y) {
                auto px = number(x), py = number(y);
                const double scale = units_to_m / 1e-6;
                if (active && !package.empty())
                    package_points[package].push_back(source_point(a));
                // Clip openings against the source Profile directly on their grid;
                // rescaling the public outline would retain its coarse quantization.
                if (opening_context && active == &model.outline)
                    opening_profile.points.push_back(
                        {std::llround(px * units_to_m / opening_context->dbu_m),
                         std::llround(py * units_to_m / opening_context->dbu_m)});
                if (active)
                    active->points.push_back({static_cast<std::int64_t>(std::llround(px * scale)),
                                              static_cast<std::int64_t>(std::llround(py * scale))});
            }
        } else if (name == "Features") {
            if (!layer_index.count(current_layer) || skipped(current_layer)) {
                const auto slot = model.report.unsupported.size();
                model.report.unsupported.push_back(
                    {"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
                annotate_report(slot, name, a, parent);
            }
        } else if (name == "Step") {
            if (const char* id = attr(a, "name"))
                model.id = id;
        } else if (name != "IPC-2581" && name != "Ecad" && name != "CadData" && name != "Stackup" &&
                   name != "Set" && name != "Content" && name != "Step" && name != "Profile" &&
                   name != "LayerFeature" && name != "Polygon" && name != "PolyBegin" &&
                   name != "PolyStepSegment" && name != "Location" && name != "Point" &&
                   name != "Layer" && name != "StackupGroup" && name != "Spec" &&
                   name != "HistoryRecord" && name != "LogisticHeader" && name != "Bom" &&
                   name != "Line" && name != "Arc" && name != "LineDesc" && name != "LineDescRef" &&
                   name != "CadHeader" && name != "Outline" && name != "General" &&
                   !material_property) {
            const auto slot = model.report.unsupported.size();
            model.report.unsupported.push_back({"IMPORT_UNSUPPORTED_ELEMENT", name, line_number()});
            annotate_report(slot, name, a, parent);
        }
    }
    void end(const char* raw) {
        auto n = local(raw);
        metadata_end();
        if (path.size() == pad_geometry_depth)
            pad_geometry_depth = 0;
        if (path.size() == pin_geometry_depth)
            pin_geometry_depth = 0;
        if (path.size() == slot_depth)
            slot_depth = 0;
        if (!user_specials.empty() && path.size() == user_specials.back().depth)
            user_specials.pop_back();
        if (path.size() == entry_user_depth)
            entry_user_depth = 0;
        if (path.size() == dictionary_user_depth)
            dictionary_user_depth = 0;
        if (n == "EntryLineDesc")
            line_entry.clear();
        if (n == "General" && path.size() == material_general_depth)
            material_general_depth = 0;
        if (n == "Package")
            package.clear();
        if (n == "Component")
            in_component = false;
        if (n == "Set") {
            set_net.clear();
            set_geometry.clear();
        }
        if (n == "Hole")
            in_hole = false;
        if (n == "Pad")
            in_pad = false;
        if (n == "PadStackDef")
            padstack.clear();
        if (n == "Layer")
            definition_layer.clear();
        if (n == "Spec")
            spec.clear();
        if (n == "EntryStandard") {
            const auto& entry = standard_entries.back();
            if (entry.consumed)
                model.report.unsupported[entry.slot] = {};
            if (!standard_dictionaries.empty() &&
                entry.depth == standard_dictionaries.back().depth + 1)
                standard_dictionaries.back().consumed &= entry.consumed;
            standard_entries.pop_back();
            standard.clear();
        }
        if (n == "DictionaryStandard") {
            const auto& dictionary = standard_dictionaries.back();
            if (dictionary.entries && dictionary.consumed)
                model.report.unsupported[dictionary.slot] = {};
            standard_dictionaries.pop_back();
        }
        if (n == "Line" || n == "Arc") {
            // Retain primitive order for first-problem reports, including forward references.
            deferred_traces.push_back(std::move(trace));
            in_trace = false;
        }
        if (n == "Polygon" || n == "Profile")
            active = nullptr;
        if (n == "LayerFeature" || n == "StackupLayer")
            current_layer.clear();
        if (!path.empty())
            path.pop_back();
    }
    static void XMLCALL on_start(void* u, const XML_Char* n, const XML_Char** a) {
        static_cast<Parser*>(u)->start(n, a);
    }
    static void XMLCALL on_end(void* u, const XML_Char* n) { static_cast<Parser*>(u)->end(n); }
};
} // namespace
struct detail::Ipc2581StreamParser::State {
    Parser parser;
    std::string error;
    State() {
        parser.parser = XML_ParserCreateNS(nullptr, ':');
        if (!parser.parser) {
            error = "cannot create Expat parser";
            return;
        }
        XML_SetUserData(parser.parser, &parser);
        XML_SetElementHandler(parser.parser, Parser::on_start, Parser::on_end);
    }
    ~State() {
        if (parser.parser)
            XML_ParserFree(parser.parser);
    }
};
detail::Ipc2581StreamParser::Ipc2581StreamParser() : state_(std::make_unique<State>()) {}
detail::Ipc2581StreamParser::~Ipc2581StreamParser() = default;
bool detail::Ipc2581StreamParser::feed(std::string_view chunk) {
    if (!state_->error.empty())
        return false;
    if (XML_Parse(state_->parser.parser, chunk.data(), static_cast<int>(chunk.size()), false) ==
        XML_STATUS_ERROR) {
        state_->error = XML_ErrorString(XML_GetErrorCode(state_->parser.parser));
        return false;
    }
    return true;
}
namespace {
ImportResult finish_parser(Parser& parser, std::string error) {
    ImportResult result;
    if (error.empty() && XML_Parse(parser.parser, "", 0, true) == XML_STATUS_ERROR)
        error = XML_ErrorString(XML_GetErrorCode(parser.parser));
    if (!error.empty()) {
        result.error = std::move(error);
        return result;
    }
    parser.resolve();
    if (!parser.failure.empty()) {
        result.error = std::move(parser.failure);
        return result;
    }
    result.model = std::move(parser.model);
    for (auto& l : result.model.layers)
        if (l.function.find("SIGNAL") != std::string::npos ||
            l.function.find("PLANE") != std::string::npos)
            l.copper = true;
    return result;
}
} // namespace
ImportResult detail::Ipc2581StreamParser::finish() {
    return finish_parser(state_->parser, state_->error);
}
ImportResult read_ipc2581(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        ImportResult result;
        result.error = "cannot open IPC-2581 file";
        return result;
    }
    detail::Ipc2581StreamParser parser;
    char buffer[64 * 1024];
    while (in) {
        in.read(buffer, sizeof(buffer));
        if (!parser.feed(std::string_view(buffer, static_cast<std::size_t>(in.gcount()))))
            break;
    }
    return parser.finish();
}
ImportResult detail::read_ipc2581_openings(const std::filesystem::path& file,
                                           SoldermaskOpeningContext& context) {
    context = {};
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        ImportResult result;
        result.error = "cannot open IPC-2581 file";
        return result;
    }
    Parser parser;
    parser.via_fraction_policy = ViaFractionPolicy::IpcFileExport;
    parser.opening_context = &context;
    std::unique_ptr<XML_ParserStruct, decltype(&XML_ParserFree)> handle(
        XML_ParserCreateNS(nullptr, ':'), XML_ParserFree);
    if (!handle) {
        ImportResult result;
        result.error = "cannot create Expat parser";
        return result;
    }
    parser.parser = handle.get();
    XML_SetUserData(parser.parser, &parser);
    XML_SetElementHandler(parser.parser, Parser::on_start, Parser::on_end);
    char buffer[64 * 1024];
    std::string error;
    while (in) {
        in.read(buffer, sizeof(buffer));
        if (XML_Parse(parser.parser, buffer, static_cast<int>(in.gcount()), false) ==
            XML_STATUS_ERROR) {
            error = XML_ErrorString(XML_GetErrorCode(parser.parser));
            break;
        }
    }
    return finish_parser(parser, std::move(error));
}

} // namespace chipcae::geometry::ecad
