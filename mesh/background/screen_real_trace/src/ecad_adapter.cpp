#include "../../../../geometry/ecad/src/soldermask_opening_internal.hpp"
#include "chipcae/geometry/ecad/ipc2581.hpp"
#include "chipcae/geometry/ecad/odbpp.hpp"
#include "detail.hpp"

#include <chipcae/material/screen_connections/contacts.hpp>
#include <chipcae/material/screen_connections/materials.hpp>
#include <cmath>
#include <iomanip>
#include <iostream>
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
    auto warnings = std::move(stack.value().warnings);
    warnings.insert(warnings.end(), registered_layers.begin(), registered_layers.end());
    return PreparedInputV1{std::move(stack.value()), std::move(poly.value()), std::move(warnings)};
} catch (const Error& error) {
    return error;
} catch (const std::exception& error) {
    return Error{"import_products", std::string("INPUT_INVALID ") + error.what()};
}
} // namespace chipcae::mesh::screen_real_trace
