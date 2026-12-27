#include "../../../../geometry/ecad/src/soldermask_opening_internal.hpp"
#include "../../../../geometry/ecad/src/via_rings.hpp"
#include "chipcae/geometry/ecad/ipc2581.hpp"
#include "chipcae/geometry/ecad/odbpp.hpp"
#include "detail.hpp"

#include <chipcae/material/screen_connections/contacts.hpp>
#include <chipcae/material/screen_connections/materials.hpp>
#include <clipper2/clipper.h>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <set>
#include <sstream>

namespace chipcae::mesh::screen_real_trace {
using namespace detail;
namespace ecad = chipcae::geometry::ecad;
namespace {
// The IPC reader multiplies micron values by 1e-6. The ODB++ reader
// converts in extended precision. Accept the two SI conversions exactly.
bool same_length(double metres, double um) {
    return metres == um * 1e-6 || metres == um / 1e6;
}

// IPC millimetre source thicknesses take a different exact double conversion path
// from micron declarations. Enumerate that path without adding a numeric tolerance.
void check_layers(const ManifestV1& manifest, const ecad::EcadModel& model) {
    if (model.layers.size() != manifest.layers.size())
        invalid("layers", "ECAD layer count differs");
    for (std::size_t i = 0; i < model.layers.size(); ++i) {
        const auto& layer = model.layers[i];
        const auto& declared = manifest.layers[i];
        const auto path = "layers/" + std::to_string(i);
        if (layer.name != declared.id || layer.material != declared.material ||
            !(same_length(layer.thickness_m, declared.thickness_um) ||
              layer.thickness_m == (declared.thickness_um / 1000) * 1e-3) ||
            declared.copper_thickness_um != (layer.copper ? declared.thickness_um : 0)) {
            std::ostringstream detail;
            detail << std::setprecision(17) << "ECAD order, material or thickness mismatch"
                   << "; imported=" << layer.name << ',' << layer.material << ','
                   << layer.thickness_m << ",copper=" << layer.copper
                   << "; declared=" << declared.id << ',' << declared.material << ','
                   << declared.thickness_um << ",copper_um=" << declared.copper_thickness_um;
            invalid(path, detail.str());
        }
        if (layer.copper && !manifest.conductivity.contains(layer.metal))
            invalid("materials", "missing conductivity for " + layer.metal);
        // to_stack emits layer names directly in its JSON strings.
        if (layer.name.find_first_of("\"\\") != std::string::npos)
            invalid(path, "layer name cannot be represented by stack exporter");
    }
}

void check_vias(const ManifestV1& manifest, const ecad::EcadModel& model, const StackModel& stack) {
    std::map<std::string, const ecad::Via*> holes;
    for (const auto& via : model.vias)
        if (!holes.emplace(via.id, &via).second)
            invalid("connections", "ambiguous imported via " + via.id);
    for (const auto& c : manifest.connections) {
        auto it = holes.find(c.id);
        auto path = "connections/" + c.id;
        const auto* drill = std::get_if<DrillV1>(&c.section);
        if (!drill) {
            if (it != holes.end())
                invalid(path, "imported via cannot also be supplemental");
            continue;
        }
        if (it == holes.end())
            invalid(path, "unresolved imported via");
        const auto& v = *it->second;
        if (v.slot_length_dbu != 0 || v.dielectric_layers.empty() ||
            !((v.start_layer == c.first && v.end_layer == c.last) ||
              (v.start_layer == c.last && v.end_layer == c.first)) ||
            !same_length(2 * v.outer_radius_dbu * model.dbu_m, drill->diameter_um) ||
            !same_length(v.plating_thickness_m, drill->wall_um))
            invalid(path, "via span or section mismatch");
        // Compare continuous DBU centers along the exact micron/mm reader paths.
        // No half-DBU allowance: a genuinely shifted drill must still fail.
        for (std::size_t d = 0; d < 2; ++d)
            if (!(same_length(v.position[d] * model.dbu_m, drill->center_um[d]) ||
                  v.position[d] == drill->center_um[d] * (1e-6 / model.dbu_m) ||
                  v.position[d] == (drill->center_um[d] / 1000) * (1e-3 / model.dbu_m)))
                invalid(path, "via center mismatch");
        for (auto index : v.dielectric_layers) {
            const auto& copper = stack.layers.at(index).copper;
            if (!copper || copper->orientation != "vertical" || copper->metal != c.metal)
                invalid(path, "imported barrel missing or wrong metal");
        }
        holes.erase(it);
    }
    if (!holes.empty())
        invalid("connections", "unaccounted imported via " + holes.begin()->first);
}
} // namespace

Expected<PreparedInputV1> prepare_inputs(const ManifestV1& m, const fs::path& staging) try {
    if (!m.missing.empty() || m.raw_layout.empty())
        invalid("originals", "incomplete input");
    auto inputs = staging / "inputs";
    if (!fs::create_directory(inputs))
        integrity("output", "staging directory reused");
    const bool ipc = m.format == "ipc2581";
    auto board = inputs / (ipc ? "board.xml" : "board.zip");
    auto mapping = inputs / "material-map.json";
    write_file(board, m.raw_layout);
    write_file(mapping, m.material_map);
    ecad::detail::SoldermaskOpeningContext openings;
    auto read =
        ipc ? ecad::detail::read_ipc2581_openings(board, openings) : ecad::read_odbpp(board);
    if (!read)
        invalid("originals", read.error);
    auto& model = read.model;
    std::string message;
    if (!(ipc ? ecad::detail::restore_solder_masks_openings(model, mapping, openings, &message)
              : ecad::restore_solder_masks(model, mapping, &message)) ||
        !ecad::apply_material_map(model, mapping, &message) ||
        !(ipc ? ecad::detail::validate_mapped_targets_openings(model, openings, &message)
              : ecad::validate_mapped_targets(model, &message)))
        invalid("material_map", message);
    fs::remove_all(inputs);
    if (!model.vias_missing_plating.empty())
        invalid("connections", "unresolved via plating");
    std::vector<std::string> registered_layers;
    std::string unsupported;
    // Reader contexts are evidence from exact XML parent/type/value checks.
    // Definitions and reference catalogs require separate physical resolution.
    const std::set<std::string> descriptive_contexts{"bom",
                                                     "header",
                                                     "step-attr",
                                                     "datum",
                                                     "spec-electrical",
                                                     "spec-text",
                                                     "doc-layer",
                                                     "outline-doc",
                                                     "empty-dict",
                                                     "pickup-point",
                                                     "outline-line-catalog",
                                                     "user-geometry-catalog",
                                                     "uninstantiated-padstack-layer",
                                                     "modeled-other-side-outline",
                                                     "content"};
    for (const auto& entry : model.report.geometry_checks)
        std::clog << entry.code << " line=" << entry.line << " " << entry.context << '\n';
    for (const auto& entry : model.report.unsupported) {
        const auto& element = entry.element;
        std::clog << "IMPORT_UNRESOLVED line=" << entry.line << " element=" << element << '\n';
        if (entry.context.starts_with("padstack-"))
            std::clog << "IMPORT_GEOMETRY_CHECK line=" << entry.line << " " << entry.context
                      << '\n';
        const auto separator = element.rfind(':');
        auto type = separator == std::string::npos ? std::string{} : element.substr(separator + 1);
        for (auto& c : type)
            if (c >= 'a' && c <= 'z')
                c -= 'a' - 'A';
        if (ipc && entry.line > 0 &&
            (descriptive_contexts.contains(entry.context) ||
             entry.context == "zero-thickness-paste")) {
            const auto evidence = "IPC source line=" + std::to_string(entry.line) +
                                  "; element=" + element + "; evidence=" + entry.context;
            registered_layers.push_back(evidence);
            std::clog << "IMPORT_REGISTERED " << evidence << '\n';
        } else if (element.starts_with("SkippedLayer:") && separator > 13 &&
                   (type == "SILKSCREEN" || type == "LEGEND")) {
            registered_layers.push_back(
                "non-thermal modeling layer: name=" + element.substr(13, separator - 13) +
                "; type=" + element.substr(separator + 1) + "; reason=silkscreen artwork");
        } else {
            if (!unsupported.empty())
                unsupported += "; ";
            unsupported += element;
        }
    }
    if (!unsupported.empty())
        throw Error{"originals", "UNSUPPORTED " + unsupported};
    check_layers(m, model);
    std::vector<std::string> opening_fills;
    for (const auto& layer : model.layers)
        if (const auto* opening = ecad::detail::enabled_opening(&openings, layer.name))
            opening_fills.push_back(opening->fill_material);
    const auto material_error = material::screen_connections::validate_material_inventory(
        model, m.conductivity, opening_fills);
    if (!material_error.empty())
        invalid("material_map", material_error);
    for (const auto& layer : model.layers) {
        std::clog << "MATERIAL_MAP layer=" << layer.name << " base=" << layer.material
                  << " k_W_mK=" << m.conductivity.at(layer.material);
        if (layer.copper)
            std::clog << " metal=" << layer.metal
                      << " metal_k_W_mK=" << m.conductivity.at(layer.metal);
        if (const auto* opening = ecad::detail::enabled_opening(&openings, layer.name)) {
            std::clog << " opening_fill=" << opening->fill_material
                      << " fill_k_W_mK=" << m.conductivity.at(opening->fill_material);
        }
        std::clog << '\n';
    }

    const auto contacts = material::screen_connections::assess_contacts(model);
    for (const auto& via : contacts.vias) {
        std::ostringstream evidence;
        evidence << std::setprecision(17) << "VIA_CONTACT id=" << via.id << " source=" << via.source
                 << " first=" << model.layers[via.first].name
                 << " last=" << model.layers[via.last].name
                 << " conductor_area_m2=" << via.conductor_area_m2 << " length_m=" << via.length_m;
        for (const auto& contact : via.contacts)
            evidence << " contact[" << model.layers[contact.layer].name
                     << "]_m2=" << contact.area_m2;
        evidence << " closed=" << via.closed;
        std::clog << evidence.str() << '\n';
    }
    std::clog << "VIA_CONTACT_API assess_contacts imported=" << model.vias.size()
              << " assessed=" << contacts.vias.size() << " accepted=" << contacts.accepted
              << " layout_sha256=" << digest(m.raw_layout)
              << " material_map_sha256=" << digest(m.material_map) << " error=" << contacts.error
              << '\n';
    if (!contacts.accepted)
        invalid("connections", contacts.error);

    auto stack_path = staging / m.stack_name, poly_path = staging / m.polyset_name;
    if (!(ipc ? ecad::detail::to_stack_openings(model, openings, stack_path, poly_path, &message)
              : ecad::to_stack(model, stack_path, poly_path, &message)))
        invalid("import_products", message);
    auto stack = load_stack(stack_path, SCREEN_TRACE_STACK_SCHEMA);
    if (!stack)
        return stack.error();
    auto poly = read_polyset(poly_path);
    if (!poly)
        return poly.error();
    std::set<std::string> expected_poly_layers;
    for (const auto& layer : model.layers) {
        expected_poly_layers.insert(layer.name);
        if (ecad::detail::enabled_opening(&openings, layer.name))
            expected_poly_layers.insert(layer.name + "#opening");
    }
    std::set<std::string> actual_poly_layers;
    for (const auto& layer : poly.value().layers)
        if (!actual_poly_layers.insert(layer.name).second)
            invalid("import_products", "duplicate polyset layer");
    if (stack.value().layers.size() != m.layers.size() ||
        actual_poly_layers != expected_poly_layers)
        invalid("import_products", "inconsistent layer count");
    for (std::size_t i = 0; i < m.layers.size(); ++i) {
        const auto& layer = stack.value().layers[i];
        const auto& source = model.layers[i];
        const bool opening = ecad::detail::enabled_opening(&openings, source.name) != nullptr;
        if (layer.name != source.name || layer.material != source.material ||
            layer.thickness != source.thickness_m ||
            (source.copper && (!layer.copper || layer.copper->metal != source.metal)) ||
            (layer.copper &&
             (!layer.copper->polygons || layer.copper->polygons->file != m.polyset_name ||
              layer.copper->polygons->layer != source.name + (opening ? "#opening" : ""))))
            invalid("import_products", "unresolved stack or polygon reference at " + source.name);
    }
    check_vias(m, model, stack.value());
    if (ipc) {
        Json views = array();
        for (const auto& component : model.components) {
            if (component.other_side_outline.points.empty())
                continue;
            const auto points = [&](const ecad::Polygon& outline) {
                Json result = array();
                for (const auto& point : outline.points)
                    result.push_back(array({point[0] * model.dbu_m, point[1] * model.dbu_m}));
                return result;
            };
            views.push_back(
                object({{"component", component.id},
                        {"package", component.package},
                        {"primary_outline_m", points(component.outline)},
                        {"other_side_outline_m", points(component.other_side_outline)},
                        {"other_side_line_width_m", component.other_side_outline_width_m}}));
        }
        if (!views.empty())
            write_file(staging / "component-views.json",
                       canonical(object({{"schema", "chipcae.component-views/1"},
                                         {"layout_sha256", digest(m.raw_layout)},
                                         {"views", views}})) +
                           "\n");
    }
    trace::AttributionInput attribution;
    const auto rings = model.vias.empty()
                           ? std::vector<ecad::detail::ViaRingLayer>{}
                           : ecad::detail::build_via_rings(model, poly.value().dbu_m);
    using PadKey = std::tuple<std::string, std::string, std::string, std::array<double, 2>>;
    std::map<PadKey, Clipper2Lib::Paths64> pad_sources;
    std::map<PadKey, double> pad_radius;
    std::set<PadKey> unsupported_analytic;
    for (const auto& source : model.pad_copper_sources) {
        Clipper2Lib::Path64 path;
        for (const auto& point : source.polygon.points)
            path.emplace_back(point[0], point[1]);
        const PadKey key{source.layer, source.padstack, source.net, source.position};
        if (!(source.circle_radius_m > 0))
            unsupported_analytic.insert(key);
        else
            pad_radius[key] = std::max(pad_radius[key], source.circle_radius_m);
        pad_sources[{source.layer, source.padstack, source.net, source.position}].push_back(
            std::move(path));
    }
    for (std::size_t owner = 0; owner < model.vias.size(); ++owner) {
        const auto& via = model.vias[owner];
        trace::HoleIdentity identity{
            via.id, via.net, via.padstack, via.start_layer, via.end_layer, std::nullopt};
        double volume = 0;
        const double outer = via.outer_radius_dbu * model.dbu_m;
        const double inner = via.inner_radius_dbu * model.dbu_m;
        const double area = std::numbers::pi * (outer - inner) * (outer + inner) +
                            2 * via.slot_length_dbu * model.dbu_m * (outer - inner);
        for (auto i : via.dielectric_layers)
            volume += area * model.layers.at(i).thickness_m;
        bool missing_endpoint = via.start_layer.empty() || via.end_layer.empty();
        bool non_circular = false, non_concentric = false;
        bool complete = !via.padstack.empty() && !missing_endpoint;
        for (const auto& layer : model.layers) {
            const auto found = pad_sources.find({layer.name, via.padstack, via.net, via.position});
            const Clipper2Lib::Paths64 empty;
            const auto& pads = found == pad_sources.end() ? empty : found->second;
            if ((layer.name == via.start_layer || layer.name == via.end_layer) && pads.empty()) {
                missing_endpoint = true;
                complete = false;
            }
            if (pads.empty())
                continue;
            const auto united = Clipper2Lib::Union(pads, Clipper2Lib::FillRule::NonZero);
            const PadKey key{layer.name, via.padstack, via.net, via.position};
            non_circular |= unsupported_analytic.contains(key);
            complete &= !unsupported_analytic.contains(key) && pad_radius.contains(key);
            // The key carries the pad position and standard circles are centred on it,
            // so matched disks should nest and their union is the largest disk. Verify
            // that on the integer source polygons instead of assuming it: the union must
            // be one ring with exactly the largest contributor's area. Otherwise the
            // analytic volume is not certified (fail closed, UNVERIFIED).
            if (!unsupported_analytic.contains(key) && pad_radius.contains(key)) {
                double largest = 0;
                for (const auto& path : pads)
                    largest = std::max(largest, std::abs(Clipper2Lib::Area(path)));
                if (united.size() != 1 || std::abs(Clipper2Lib::Area(united)) != largest) {
                    non_concentric = true;
                    complete = false;
                }
            }
            const double radius = pad_radius.contains(key) ? pad_radius.at(key) : 0;
            volume += std::numbers::pi * radius * radius * layer.thickness_m;
            PolysetLayer shape{layer.name, {0}, {}};
            const double ratio = model.dbu_m / poly.value().dbu_m;
            const double scale = std::round(ratio);
            if (scale < 1 || std::abs(scale - ratio) > 1e-12 * std::abs(ratio))
                invalid("attribution", "source DBU does not divide polyset lattice");
            for (const auto& path : united) {
                for (const auto& point : path)
                    for (auto value : {point.x, point.y}) {
                        const long double scaled = static_cast<long double>(value) * scale;
                        if (!std::isfinite(scaled) || std::abs(scaled) >= 0x1p60L ||
                            std::round(scaled) != scaled)
                            invalid("attribution", "source coordinate outside polyset lattice");
                        shape.coordinates.push_back(static_cast<std::int64_t>(scaled));
                    }
                shape.ring_offsets.push_back(
                    static_cast<std::int64_t>(shape.coordinates.size() / 2));
            }
            attribution.sources.push_back({std::move(shape), owner});
        }
        if (complete)
            identity.analytic_union_m3 = volume;
        else
            identity.unverified_reason = via.padstack.empty() ? "no_padstack"
                                         : non_circular       ? "non_circular_pad"
                                         : non_concentric     ? "non_concentric_pad"
                                         : missing_endpoint   ? "missing_endpoint_pad"
                                                              : "other";
        attribution.holes.push_back(std::move(identity));
        std::clog << "VIA_ATTRIBUTION_SOURCE id=" << via.id << " line=" << via.source_line
                  << " complete=" << complete << '\n';
    }
    for (std::size_t i = 0; i < rings.size(); ++i)
        for (std::size_t r = 0; r < rings[i].owners.size(); ++r)
            attribution.rings.push_back(
                {model.layers[i].name, model.layers[i].polygons.size() + r, rings[i].owners[r]});
    auto warnings = std::move(stack.value().warnings);
    warnings.insert(warnings.end(), registered_layers.begin(), registered_layers.end());
    return PreparedInputV1{std::move(stack.value()),
                           std::move(poly.value()),
                           std::move(warnings),
                           std::move(attribution)};
} catch (const Error& error) {
    return error;
} catch (const std::exception& error) {
    return Error{"import_products", std::string("INPUT_INVALID ") + error.what()};
}
} // namespace chipcae::mesh::screen_real_trace
