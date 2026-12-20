// SPDX-License-Identifier: Apache-2.0
#include "generate.hpp"

#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace mapping_fixtures {
Polygon rectangle(std::string id,
                  std::string layer,
                  std::int64_t x0,
                  std::int64_t y0,
                  std::int64_t x1,
                  std::int64_t y1) {
    return {std::move(id), std::move(layer), {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, {}};
}
Vector half(std::string name) {
    Vector v;
    v.name = std::move(name);
    v.layout.copper = {rectangle("strip", "L0", 0, 0, 4, 2)};
    v.observation.cells = {{8, {0.5, 0.5}, {2, 2, 2}}};
    v.observation.layer_copper_volumes = {8};
    v.expected = {{"cell_volume", "cell/0", Status::pass, "m^3"},
                  {"layer_volume", "L0", Status::pass, "m^3"},
                  {"fraction", "cell/0", Status::pass, "1"},
                  {"tensor", "cell/0", Status::pass, "W/(m*K)"}};
    return v;
}
std::vector<Vector> positive_vectors() {
    std::vector<Vector> out;
    out.push_back(half("half_copper"));
    auto v = half("full_copper");
    v.layout.copper = {rectangle("full", "L0", 0, 0, 4, 4)};
    v.observation.cells = {{16, {0, 1}, {4, 4, 4}}};
    v.observation.layer_copper_volumes = {16};
    out.push_back(v);
    v = half("zero_copper");
    v.layout.copper.clear();
    v.observation.cells = {{0, {1, 0}, {1, 1, 1}}};
    v.observation.layer_copper_volumes = {0};
    out.push_back(v);
    v.name = "zero_power_empty_source_keeps_geometry";
    v.layout.source_power = 0;
    out.push_back(v);
    v = half("overlap_union");
    v.layout.copper.push_back(rectangle("overlap", "L0", 1, 0, 3, 2));
    out.push_back(v);
    v = half("explicit_hole");
    v.layout.copper = {rectangle("ring", "L0", 0, 0, 4, 4)};
    v.layout.copper[0].holes = {{{1, 1}, {3, 1}, {3, 3}, {1, 3}}};
    v.observation.cells = {{12, {0.25, 0.75}, {2.5, 2.5, 2.5}}};
    v.observation.layer_copper_volumes = {12};
    out.push_back(v);
    v = half("boundary_clipping");
    v.layout.copper = {rectangle("crossing", "L0", -2, 0, 6, 2)};
    out.push_back(v);
    for (const auto& name : {"plus45", "minus45"}) {
        v = half(name);
        v.layout.copper = {{"diagonal", "L0", {{0, 0}, {4, 4}, {0, 4}}, {}}};
        if (v.name == "minus45")
            v.layout.copper[0].outer = {{0, 4}, {4, 0}, {4, 4}};
        v.expected.push_back({"directionality", "cell/0", Status::unverified, "1", true});
        out.push_back(v);
    }
    v = half("partial_cell_nonuniform_layers");
    v.layout.dimensions = {1, 1, 2};
    v.layout.z = {0, 2, 5};
    v.layout.layers = {{"L0", 1, 3}, {"L1", 3, 5}};
    v.layout.copper.push_back(rectangle("upper", "L1", 0, 0, 4, 2));
    v.observation.cells = {{8, {0.75, 0.25}, {1.5, 1.5, 1.5}}, {24, {0.5, 0.5}, {2, 2, 2}}};
    v.observation.layer_copper_volumes = {16, 16};
    v.expected = {{"cell_volume", "cell/0", Status::pass, "m^3"},
                  {"cell_volume", "cell/1", Status::pass, "m^3"},
                  {"layer_volume", "L0", Status::pass, "m^3"},
                  {"layer_volume", "L1", Status::pass, "m^3"}};
    out.push_back(v);
    for (double bound : {1.6, 2.5}) {
        v = half(bound < 2 ? "wiener_lower_inclusive" : "wiener_upper_inclusive");
        v.observation.cells[0].conductivity = {bound, bound, bound};
        out.push_back(v);
    }
    v = half("scalar_tensor");
    v.observation.tensor_kind = "scalar";
    out.push_back(v);
    v = half("case_sensitive_ids");
    v.layout.copper.push_back(rectangle("Strip", "L0", 0, 0, 4, 2));
    v.expected.push_back({"input", "layout", Status::pass, "1"});
    out.push_back(v);
    v = half("connected_strip");
    v.observation.bridges = {{"bridge", "L0", "x", true}};
    v.expected.push_back({"connectivity", "bridge", Status::pass, "1"});
    out.push_back(v);
    return out;
}

std::vector<Vector> mutations() {
    std::vector<Vector> out;
    const auto add = [&](std::string name,
                         const std::function<void(Vector&)>& mutate,
                         std::string check,
                         std::string object = "cell/0",
                         Status status = Status::fail,
                         std::string unit = "1") {
        auto v = half(std::move(name));
        mutate(v);
        v.expected = {{std::move(check), std::move(object), status, std::move(unit), true}};
        out.push_back(std::move(v));
    };
    add(
        "volume_above_gate",
        [](auto& v) { v.observation.cells[0].copper_volume += 1e-8; },
        "cell_volume",
        "cell/0",
        Status::fail,
        "m^3");
    add(
        "volume_below_gate",
        [](auto& v) { v.observation.cells[0].copper_volume -= 1e-8; },
        "cell_volume",
        "cell/0",
        Status::fail,
        "m^3");
    add(
        "zero_requires_exact_zero",
        [](auto& v) {
            v.layout.copper.clear();
            v.observation.cells[0] = {std::numeric_limits<double>::denorm_min(), {1, 0}, {1, 1, 1}};
            v.observation.layer_copper_volumes = {0};
        },
        "cell_volume",
        "cell/0",
        Status::fail,
        "m^3");
    for (const auto& name : {"negative_eigenvalue",
                             "zero_eigenvalue",
                             "nan_tensor",
                             "infinite_tensor",
                             "copper_fraction_as_conductivity",
                             "wiener_step_below",
                             "wiener_step_above"}) {
        add(
            name,
            [name](auto& v) {
                double bad = -1;
                const std::string n(name);
                if (n == "zero_eigenvalue")
                    bad = 0;
                if (n == "nan_tensor")
                    bad = std::numeric_limits<double>::quiet_NaN();
                if (n == "infinite_tensor")
                    bad = std::numeric_limits<double>::infinity();
                if (n == "copper_fraction_as_conductivity")
                    bad = 0.5;
                if (n == "wiener_step_below")
                    bad = std::nextafter(1.6, 0.0);
                if (n == "wiener_step_above")
                    bad = std::nextafter(2.5, std::numeric_limits<double>::infinity());
                v.observation.cells[0].conductivity[1] = bad;
            },
            "tensor",
            "cell/0",
            Status::fail,
            "W/(m*K)");
    }
    add(
        "wrong_fraction_inside_wiener",
        [](auto& v) { v.observation.cells[0].fractions = {0.25, 0.75}; },
        "fraction");
    add(
        "fraction_out_of_range",
        [](auto& v) { v.observation.cells[0].fractions = {-0.1, 1.1}; },
        "fraction");
    add(
        "fraction_partition",
        [](auto& v) { v.observation.cells[0].fractions = {0.4, 0.5}; },
        "fraction");
    add(
        "fraction_nan",
        [](auto& v) {
            v.observation.cells[0].fractions[0] = std::numeric_limits<double>::quiet_NaN();
        },
        "fraction");
    add(
        "unsupported_tensor",
        [](auto& v) { v.observation.tensor_kind = "inplane2_kz"; },
        "input",
        "observation");
    add(
        "wrong_tensor_enum_case",
        [](auto& v) { v.observation.tensor_kind = "Diag3"; },
        "input",
        "observation");
    add(
        "duplicate_polygon_id",
        [](auto& v) { v.layout.copper.push_back(v.layout.copper[0]); },
        "input",
        "strip");
    add(
        "duplicate_layer_id",
        [](auto& v) { v.layout.layers.push_back(v.layout.layers[0]); },
        "input",
        "L0");
    add(
        "duplicate_material_id",
        [](auto& v) { v.layout.materials.push_back(v.layout.materials[0]); },
        "input",
        "dielectric");
    add("missing_layer", [](auto& v) { v.layout.layers.clear(); }, "input", "layout");
    add("missing_material", [](auto& v) { v.layout.materials.clear(); }, "input", "layout");
    add(
        "unresolved_layer",
        [](auto& v) { v.layout.copper[0].layer = "missing"; },
        "input",
        "strip");
    add(
        "missing_reference",
        [](auto& v) { v.observation.evidence_refs = {"absent"}; },
        "input",
        "absent");
    add("invalid_dimensions", [](auto& v) { v.layout.dimensions[0] = 0; }, "input", "layout");
    add(
        "product_overflow",
        [](auto& v) { v.layout.dimensions = {std::numeric_limits<std::size_t>::max(), 2, 2}; },
        "input",
        "layout");
    add("invalid_layer_thickness", [](auto& v) { v.layout.layers[0].top = 0; }, "input", "L0");
    add(
        "negative_volume",
        [](auto& v) { v.observation.cells[0].copper_volume = -1; },
        "input",
        "cell/0");
    add(
        "nan_volume",
        [](auto& v) {
            v.observation.cells[0].copper_volume = std::numeric_limits<double>::quiet_NaN();
        },
        "input",
        "cell/0");
    add(
        "infinite_volume",
        [](auto& v) {
            v.observation.cells[0].copper_volume = std::numeric_limits<double>::infinity();
        },
        "input",
        "cell/0");
    add("missing_cells", [](auto& v) { v.observation.cells.clear(); }, "input", "observation");
    add(
        "missing_required_geometry",
        [](auto& v) { v.layout.required_geometry = false; },
        "input",
        "layout");
    add(
        "unknown_connectivity",
        [](auto& v) {
            v.layout.connectivity_evidence = false;
            v.observation.bridges = {{"bridge", "L0", "x", true}};
        },
        "connectivity",
        "bridge",
        Status::unverified);
    add(
        "vendor_without_original",
        [](auto& v) {
            v.layout.original_layout = false;
            v.observation.vendor_equivalent = true;
        },
        "applicability",
        "layout",
        Status::unverified);
    add(
        "known_failure_precedes_missing_evidence",
        [](auto& v) {
            v.layout.connectivity_evidence = false;
            v.observation.cells[0].copper_volume = 7;
        },
        "cell_volume",
        "cell/0",
        Status::fail,
        "m^3");
    for (const auto& name : {"slit_false_bridge", "island_false_bridge"}) {
        add(
            name,
            [name](auto& v) {
                if (std::string(name) == "slit_false_bridge")
                    v.layout.copper = {rectangle("a", "L0", 0, 0, 2, 2),
                                       rectangle("b", "L0", 3, 0, 4, 4)};
                else
                    v.layout.copper = {rectangle("island", "L0", 1, 0, 3, 4)};
                v.observation.bridges = {{"bridge", "L0", "x", true}};
            },
            "connectivity",
            "bridge");
    }
    auto v = half("cell_errors_do_not_cancel");
    v.layout.dimensions = {2, 1, 1};
    v.layout.x = {0, 2, 4};
    v.observation.cells = {{3, {0.5, 0.5}, {2, 2, 2}}, {5, {0.5, 0.5}, {2, 2, 2}}};
    v.expected = {{"cell_volume", "cell/0", Status::fail, "m^3", true},
                  {"cell_volume", "cell/1", Status::fail, "m^3", true},
                  {"layer_volume", "L0", Status::pass, "m^3"}};
    out.push_back(v);
    v = positive_vectors()[9];
    v.name = "layer_errors_do_not_cancel";
    v.observation.layer_copper_volumes = {15, 17};
    v.expected = {{"layer_volume", "L0", Status::fail, "m^3", true},
                  {"layer_volume", "L1", Status::fail, "m^3", true}};
    out.push_back(v);
    // Annulus wholly inside the XY cell: exact reference 3*pi, no polygonized circle.
    for (const auto& name : {"blind_via",
                             "buried_via",
                             "false_through_span",
                             "reversed_endpoints",
                             "missing_contact",
                             "duplicate_contribution",
                             "duplicate_via_identity",
                             "conflicting_via_identity"}) {
        v = half(name);
        v.layout.x = {-4, 4};
        v.layout.y = {-4, 4};
        v.layout.z = {0, 1, 2, 3};
        v.layout.dimensions = {1, 1, 3};
        v.layout.layers = {{"L0", 0, 1}, {"L1", 1, 2}, {"L2", 2, 3}};
        v.layout.copper = {rectangle("pad0", "L0", -4, -4, 4, 4),
                           rectangle("pad1", "L1", -4, -4, 4, 4),
                           rectangle("pad2", "L2", -4, -4, 4, 4)};
        v.layout.vias = {{"via", "L0", "L1", {0, 0}, 1, 2}};
        v.observation.cells.assign(3, {64, {0, 1}, {4, 4, 4}});
        v.observation.layer_copper_volumes = {64, 64, 64};
        v.observation.connections = {{"connection", "via", "L0", "L1", 3 * std::numbers::pi}};
        Status status = Status::fail;
        std::string check = "connection", object = "connection";
        if (v.name == "blind_via" || v.name == "buried_via")
            status = Status::pass;
        if (v.name == "buried_via") {
            v.layout.layers.push_back({"L3", 3, 4});
            v.layout.z.push_back(4);
            v.layout.dimensions[2] = 4;
            v.layout.copper.push_back(rectangle("pad3", "L3", -4, -4, 4, 4));
            v.layout.vias[0].first_layer = "L1";
            v.layout.vias[0].last_layer = "L2";
            v.observation.connections[0].first_layer = "L1";
            v.observation.connections[0].last_layer = "L2";
            v.observation.cells.push_back({64, {0, 1}, {4, 4, 4}});
            v.observation.layer_copper_volumes.push_back(64);
        }
        if (v.name == "false_through_span")
            v.observation.connections[0].last_layer = "L2";
        if (v.name == "reversed_endpoints")
            std::swap(v.observation.connections[0].first_layer,
                      v.observation.connections[0].last_layer);
        if (v.name == "missing_contact")
            v.layout.copper.erase(v.layout.copper.begin() + 1);
        if (v.name == "duplicate_contribution") {
            auto c = v.observation.connections[0];
            c.id = "duplicate";
            v.observation.connections.push_back(c);
        }
        if (v.name == "duplicate_via_identity" || v.name == "conflicting_via_identity") {
            v.layout.vias.push_back(v.layout.vias[0]);
            if (v.name == "conflicting_via_identity")
                v.layout.vias[1].last_layer = "L2";
            check = "input";
            object = "via";
        }
        v.expected = {{check, object, status, "1", status != Status::pass}};
        out.push_back(v);
    }
    add(
        "missing_connection",
        [](auto& v) {
            v.layout.layers.push_back({"L1", 1, 2});
            v.layout.z = {0, 1, 2};
            v.layout.dimensions = {1, 1, 2};
            v.layout.copper.push_back(rectangle("upper", "L1", 0, 0, 4, 2));
            v.layout.vias = {{"via", "L0", "L1", {2, 1}, 0, 1}};
            v.observation.cells.push_back(v.observation.cells[0]);
            v.observation.layer_copper_volumes = {8, 8};
        },
        "connection",
        "via");
    add(
        "rational_overflow",
        [](auto& v) {
            const auto m = std::numeric_limits<std::int64_t>::max();
            v.layout.copper[0].outer = {{-m, -m}, {m, m}, {-m, m}};
        },
        "input",
        "strip");
    add("invalid_axis", [](auto& v) { v.layout.x = {4, 0}; }, "input", "layout");
    add(
        "invalid_scale",
        [](auto& v) { v.layout.metres_per_dbu = std::numeric_limits<double>::quiet_NaN(); },
        "input",
        "layout");
    add(
        "unknown_layout_schema",
        [](auto& v) { v.layout.schema = "mapping-layout/2"; },
        "input",
        "layout");
    add(
        "unknown_observation_schema",
        [](auto& v) { v.observation.schema = "mapping-observation/2"; },
        "input",
        "observation");
    v = half("analytic_annulus");
    v.layout.x = {-4, 4};
    v.layout.y = {-4, 4};
    v.layout.z = {0, 1, 2};
    v.layout.dimensions = {1, 1, 2};
    v.layout.layers = {{"L0", 0, 1}, {"L1", 1, 2}};
    v.layout.copper.clear();
    v.layout.vias = {{"via", "L0", "L1", {0, 0}, 1, 2}};
    const double fraction = 3 * std::numbers::pi / 64;
    v.observation.cells.assign(2,
                               {3 * std::numbers::pi, {1 - fraction, fraction}, {1.5, 1.5, 1.5}});
    v.observation.layer_copper_volumes = {3 * std::numbers::pi, 3 * std::numbers::pi};
    v.expected = {{"cell_volume", "cell/0", Status::pass, "m^3"},
                  {"cell_volume", "cell/1", Status::pass, "m^3"},
                  {"layer_volume", "L0", Status::pass, "m^3"},
                  {"layer_volume", "L1", Status::pass, "m^3"}};
    out.push_back(v);
    v.name = "clipped_circle_missing_evidence";
    v.layout.x = {0, 4};
    v.expected = {{"cell_volume", "cell/0", Status::unverified, "m^3", true}};
    out.push_back(v);
    return out;
}
Vector million_cells() {
    auto v = half("million_cells_resource");
    v.layout.dimensions = {100, 100, 100};
    v.layout.x.clear();
    v.layout.y.clear();
    v.layout.z.clear();
    for (std::int64_t i = 0; i <= 100; ++i) {
        v.layout.x.push_back(i);
        v.layout.y.push_back(i);
        v.layout.z.push_back(i);
    }
    v.layout.layers = {{"L0", 0, 100}};
    v.layout.copper = {rectangle("full", "L0", 0, 0, 100, 100)};
    v.observation.cells.assign(1'000'000, {1, {0, 1}, {4, 4, 4}});
    v.observation.layer_copper_volumes = {1'000'000};
    v.expected = {{"cell_volume", "cell/999999", Status::pass, "m^3"},
                  {"layer_volume", "L0", Status::pass, "m^3"}};
    return v;
}
} // namespace mapping_fixtures
