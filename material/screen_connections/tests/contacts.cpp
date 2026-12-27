#include <algorithm>
#include <chipcae/material/screen_connections/contacts.hpp>
#include <chipcae/material/screen_connections/materials.hpp>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>

using namespace chipcae::material::screen_connections;
namespace ecad = chipcae::geometry::ecad;
namespace {
int failures = 0;
void check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL " << message << '\n';
        ++failures;
    }
}
ecad::Polygon rect(std::int64_t x0, std::int64_t y0, std::int64_t x1, std::int64_t y1) {
    return {{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}};
}
ecad::EcadModel model() {
    ecad::EcadModel m;
    m.dbu_m = 1e-6;
    for (std::size_t i = 0; i < 5; ++i) {
        ecad::EcadLayer l;
        l.name = "L" + std::to_string(i);
        l.copper = i % 2 == 0;
        l.thickness_m = 10e-6;
        l.material = "base_eq";
        if (l.copper)
            l.polygons = {rect(900, 1900, 1100, 2100)};
        m.layers.push_back(l);
    }
    ecad::Via v;
    v.id = "via";
    v.padstack = "stack";
    v.plating_source = "synthetic";
    v.plating_reference = "fixture";
    v.start_layer = "L0";
    v.end_layer = "L4";
    v.dielectric_layers = {1, 3};
    v.position = {1000, 2000};
    v.outer_radius_dbu = 100;
    v.inner_radius_dbu = 80;
    m.vias.push_back(v);
    return m;
}
void near(double actual, double expected, const char* name) {
    check(std::abs(actual - expected) <= 1e-22 + 1e-12 * std::abs(expected), name);
}
} // namespace
int main() {
    ecad::EcadModel mapped;
    ecad::EcadLayer mask;
    mask.name = "B.Mask";
    mask.material = "soldermask_lpi_eq";
    mapped.layers.push_back(mask);
    std::map<std::string, double> inventory{{"soldermask_lpi_eq", 0.2},
                                            {"air_opening_reg", 0.02551}};
    check(validate_material_inventory(mapped, inventory, {"air_opening_reg"}).empty(),
          "actual B.Mask and air material inventory");
    check(mapped.layers[0].name == "B.Mask", "material validation retains source name");
    check(!validate_material_inventory(mapped, inventory, {"unknown"}).empty(),
          "unknown opening material blocked");
    mapped.layers[0].material = "unknown_eq";
    check(!validate_material_inventory(mapped, inventory, {}).empty(), "unknown base blocked");
    mapped.layers[0].material = "soldermask_lpi_eq";
    mapped.layers[0].copper = true;
    mapped.layers[0].metal = "unknown";
    check(!validate_material_inventory(mapped, inventory, {}).empty(), "unknown metal blocked");
    mapped.layers[0].copper = false;
    inventory["air_opening_reg"] = 0.026;
    check(!validate_material_inventory(mapped, inventory, {}).empty(), "air ruling enforced");
    inventory["air_opening_reg"] = std::numeric_limits<double>::quiet_NaN();
    check(!validate_material_inventory(mapped, inventory, {}).empty(), "nonfinite air blocked");
    auto m = model();
    auto r = assess_contacts(m);
    const double ring = std::numbers::pi * 3600e-12;
    check(r.accepted && r.vias.size() == 1 && r.vias[0].closed, "real ring endpoints");
    if (r.vias.size() != 1)
        return 1;
    near(r.vias[0].conductor_area_m2, ring, "analytic ring area");
    near(r.vias[0].length_m, 40e-6, "actual layer length");
    for (const auto& c : r.vias[0].contacts)
        near(c.area_m2, ring, "ring copper intersection");
    m.vias[0].inner_radius_dbu = 0;
    r = assess_contacts(m);
    check(r.accepted, "solid circular fill");
    near(r.vias[0].contacts[0].area_m2, std::numbers::pi * 10000e-12, "disk area");
    m = model();
    // Overlapping polygons are a union, never a double area or parity cancellation.
    m.layers[0].polygons = {rect(900, 1900, 1050, 2100), rect(950, 1900, 1100, 2100)};
    r = assess_contacts(m);
    near(r.vias[0].contacts[0].area_m2, ring, "overlap union");
    m.layers[0].polygons = {rect(1000, 1900, 1100, 2100)};
    r = assess_contacts(m);
    check(r.accepted, "half pad contact");
    near(r.vias[0].contacts[0].area_m2, ring / 2, "half ring analytic contact");
    m.layers[0].polygons = {rect(980, 1980, 1020, 2020)};
    r = assess_contacts(m);
    check(!r.accepted && !r.vias[0].closed, "pad in annular void is open");
    m.layers[0].polygons = {rect(1100, 1900, 1200, 2100)};
    check(!assess_contacts(m).accepted, "tangent has zero contact area");
    m.vias[0].position[0] += 0.05;
    check(assess_contacts(m).accepted, "fractional center enters tangent pad");
    m.vias[0].position[0] -= 0.10;
    check(!assess_contacts(m).accepted, "fractional center leaves tangent pad");
    m.vias[0].position[0] = std::numeric_limits<double>::quiet_NaN();
    check(!assess_contacts(m).accepted, "nonfinite center blocked");
    m.vias[0].position[0] = 1000;
    m.layers[0].polygons = {rect(1101, 1900, 1200, 2100)};
    check(!assess_contacts(m).accepted, "offset pad");
    m = model();
    m.layers[4].polygons.clear();
    check(!assess_contacts(m).accepted, "broken upper endpoint");
    m.layers[4].polygons = {rect(2000, 2900, 2200, 3100)};
    check(!assess_contacts(m).accepted, "remote copper island");
    m = model();
    m.layers[0].polygons.push_back(rect(2000, 2900, 2200, 3100));
    check(assess_contacts(m).accepted, "unrelated island does not break local contact");
    m = model();
    auto other = m.vias[0];
    other.id = "second-span";
    other.start_layer = "L2";
    other.dielectric_layers = {3};
    m.vias.push_back(other);
    r = assess_contacts(m);
    check(r.accepted && r.vias.size() == 2, "same XY reused across different layer spans");
    near(r.vias[1].length_m, 20e-6, "separate span length");
    m.layers[0].polygons.clear();
    r = assess_contacts(m);
    check(!r.accepted && !r.vias[0].closed && r.vias[1].closed, "span-specific endpoint");
    m = model();
    m.vias.push_back(m.vias[0]);
    check(!assess_contacts(m).accepted, "ambiguous identity");
    m = model();
    m.vias[0].end_layer = "missing";
    check(!assess_contacts(m).accepted, "unknown layer");
    m = model();
    std::swap(m.vias[0].start_layer, m.vias[0].end_layer);
    check(!assess_contacts(m).accepted, "reverse interval");
    m = model();
    m.vias[0].dielectric_layers = {1};
    check(!assess_contacts(m).accepted, "incomplete interval");
    m = model();
    m.vias[0].outer_radius_dbu = std::numeric_limits<double>::quiet_NaN();
    check(!assess_contacts(m).accepted, "nonfinite radius");
    m = model();
    m.vias[0].slot_length_dbu = 1;
    check(!assess_contacts(m).accepted, "unsupported slot remains blocked");
    m = model();
    m.vias[0].padstack.clear();
    check(assess_contacts(m).accepted, "direct drill source needs no padstack reference");
    m = model();
    for (auto& layer : m.layers)
        for (auto& polygon : layer.polygons)
            for (auto& point : polygon.points) {
                point[0] -= 1000000000;
                point[1] -= 2000000000;
            }
    m.vias[0].position[0] -= 1000000000;
    m.vias[0].position[1] -= 2000000000;
    r = assess_contacts(m);
    check(r.accepted, "translated negative coordinates outside any fixed domain");
    near(r.vias[0].contacts[0].area_m2, ring, "translation invariant area");
    m = model();
    m.layers[2].polygons.clear();
    r = assess_contacts(m);
    check(r.accepted && r.vias[0].contacts[1].area_m2 < 1e-30,
          "barrel continuity independent of intermediate plane contact");
    m = model();
    auto hole = rect(890, 1890, 1110, 2110);
    std::reverse(hole.points.begin(), hole.points.end());
    m.layers[0].polygons = {rect(800, 1800, 1200, 2200), hole};
    check(!assess_contacts(m).accepted, "copper union preserves negative winding hole");
    m = model();
    m.vias[0].plating_reference.clear();
    check(!assess_contacts(m).accepted, "missing plating evidence");
    std::cout << "real contact failures=" << failures << '\n';
    return failures == 0 ? 0 : 1;
}
