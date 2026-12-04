#ifndef CHIPCAE_SOLDERMASK_OPENING_STACK_VALIDATION
#error "Opening acceptance must link chipcae_stack and validate CLI products"
#endif

#include "../../../geometry/ecad/src/soldermask_opening_internal.hpp"
#include "chipcae/geometry/ecad/ipc2581.hpp"
#include "chipcae/schema/stack.hpp"
#include "stack_writer.hpp"

#include <algorithm>
#include <clipper2/clipper.h>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <jsoncons/json.hpp>
#include <limits>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {
namespace fs = std::filesystem;
namespace clip = Clipper2Lib;
namespace ecad = chipcae::geometry::ecad;
namespace mesh = chipcae::mesh;
using J = jsoncons::json;
const fs::path source{CHIPCAE_SOURCE_DIR};
const auto schema = source / "schema/stack-0.2.schema.json";
// Frozen I1 patch 2, sections 1.7-1.8: 256-vertex area-corrected circles on the
// 1e-7 m grid, r >= 10 um; the same 3e-4 gate covers the 15 union scan cases.
constexpr double tolerance = 3e-4;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
std::string bytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    require(bool(in), "cannot read " + file.string());
    return {(std::istreambuf_iterator<char>(in)), {}};
}
J json(const fs::path& file) {
    return J::parse(bytes(file));
}
const J& named(const J& layers, const std::string& name) {
    for (const auto& layer : layers.array_range())
        if (layer.at("name").as<std::string>() == name)
            return layer;
    throw std::runtime_error("missing JSON layer " + name);
}
const mesh::PolysetLayer& named(const mesh::Polyset& ps, const std::string& name) {
    for (const auto& layer : ps.layers)
        if (layer.name == name)
            return layer;
    throw std::runtime_error("missing polyset layer " + name + "; Circle opening was not exported");
}
clip::Paths64 paths(const mesh::PolysetLayer& layer) {
    clip::Paths64 result;
    require(!layer.ring_offsets.empty() && layer.ring_offsets.front() == 0,
            "polyset offsets must start at zero");
    require(layer.coordinates.size() % 2 == 0, "odd coordinate count");
    require(layer.ring_offsets.back() == static_cast<std::int64_t>(layer.coordinates.size() / 2),
            "polyset final offset");
    for (std::size_t i = 1; i < layer.ring_offsets.size(); ++i) {
        const auto first = layer.ring_offsets[i - 1], last = layer.ring_offsets[i];
        require(first >= 0 && last >= first &&
                    last <= static_cast<std::int64_t>(layer.coordinates.size() / 2),
                "invalid ring offsets");
        clip::Path64 ring;
        for (auto k = first; k < last; ++k) {
            const auto offset = static_cast<std::size_t>(k) * 2;
            ring.emplace_back(layer.coordinates[offset], layer.coordinates[offset + 1]);
        }
        require(ring.size() >= 3, "degenerate opening ring");
        result.push_back(std::move(ring));
    }
    return result;
}
std::int64_t signed_area2(const clip::Paths64& polygons) {
    std::int64_t area = 0;
    for (const auto& ring : polygons) {
        if (ring.empty())
            continue;
        auto previous = ring.back();
        for (const auto& p : ring) {
            // These synthetic 10 mm boards fit int64 even on a 0.1 nm grid.
            require(std::abs(p.x) <= 100000000 && std::abs(p.y) <= 100000000,
                    "synthetic geometry exceeds exact area accumulator bounds");
            area += previous.x * p.y - previous.y * p.x;
            previous = p;
        }
    }
    return area;
}
std::int64_t area2(const clip::Paths64& paths) {
    return std::abs(signed_area2(paths));
}
clip::Paths64 profile(double dbu) {
    const auto edge = std::llround(.010 / dbu);
    const auto zero = 0LL;
    require(std::abs(edge * dbu - .010) <= 1e-12, "profile edge must lie on dbu grid");
    return {{{zero, zero}, {edge, zero}, {edge, edge}, {zero, edge}}};
}
mesh::Polyset polyset(const fs::path& dir, const fs::path& filename = "board.polyset") {
    auto ps = mesh::read_polyset(dir / filename);
    require(bool(ps), ps ? "" : "read_polyset: " + ps.error().reason);
    require(std::isfinite(ps.value().dbu_m) && ps.value().dbu_m > 0, "invalid polyset dbu");
    return std::move(ps.value());
}
mesh::Polyset opening_polyset(const fs::path& dir) {
    const auto document = json(dir / "stack.json");
    const auto& polygons = named(document.at("layers"), "F.Mask").at("copper").at("polygons");
    return polyset(dir, polygons.at("file").as<std::string>());
}
void successful(const fs::path& dir) {
    const auto exit = bytes(dir / "exit.txt");
    require(exit == "0", "CLI exit=" + exit + ": " + bytes(dir / "stderr.txt"));
}
// Only applies to circles of equal radius.
double lens(double radius, double distance) {
    if (distance >= 2 * radius)
        return 0;
    if (distance <= 0)
        return std::numbers::pi * radius * radius;
    return 2 * radius * radius * std::acos(distance / (2 * radius)) -
           .5 * distance * std::sqrt(4 * radius * radius - distance * distance);
}
double reference_area(const J& test) {
    const auto& circles = test.at("circles");
    require(!circles.empty(), "geometry case requires independent source circles");
    const auto mode = test.at("mode").as<std::string>();
    // In the four-circle fixture every triple includes a disjoint pair. This
    // independently proves the <=2 coverage required by the pairwise lens oracle.
    auto disjoint = [&](std::size_t i, std::size_t j) {
        const auto& a = circles.at(i);
        const auto& b = circles.at(j);
        return std::hypot(a.at(0).as<double>() - b.at(0).as<double>(),
                          a.at(1).as<double>() - b.at(1).as<double>()) >=
               a.at(2).as<double>() + b.at(2).as<double>();
    };
    for (std::size_t i = 0; i < circles.size(); ++i)
        for (std::size_t j = i + 1; j < circles.size(); ++j)
            for (std::size_t k = j + 1; k < circles.size(); ++k)
                require(disjoint(i, j) || disjoint(i, k) || disjoint(j, k),
                        "analytic reference requires source coverage multiplicity <=2");
    double area = 0;
    for (const auto& circle : circles.array_range()) {
        const auto radius = circle.at(2).as<double>() * 1e-3; // source mm -> m
        area += std::numbers::pi * radius * radius;
    }
    // Synthetic scans and the four-circle hole have no positive-area triple overlaps.
    for (std::size_t i = 0; i < circles.size(); ++i)
        for (std::size_t k = i + 1; k < circles.size(); ++k) {
            const double radius = circles.at(i).at(2).as<double>() * 1e-3;
            // Source radii are in mm; compare on the 1e-7 m grid.
            const auto radius_dbu = std::llround(circles.at(i).at(2).as<double>() * 1e4);
            const auto other_radius_dbu = std::llround(circles.at(k).at(2).as<double>() * 1e4);
            require(radius_dbu == other_radius_dbu,
                    test.at("name").as<std::string>() +
                        ": equal-radius lens requires equal radii (1e-7 m dbu): " +
                        std::to_string(radius_dbu) + " vs " + std::to_string(other_radius_dbu));
            const double dx = circles.at(i).at(0).as<double>() - circles.at(k).at(0).as<double>();
            const double dy = circles.at(i).at(1).as<double>() - circles.at(k).at(1).as<double>();
            area -= lens(radius, std::hypot(dx, dy) * 1e-3);
        }
    return mode == "half" ? area / 2 : area;
}
// Independent reference contract: MathWorld, "Circle-Circle Intersection":
// https://mathworld.wolfram.com/Circle-CircleIntersection.html
// Two sectors minus the common triangles reduce, for R=r, to the old lens formula.
// TEST-FIRST compilation stub for the planned general oracle. Keep the old
// equal-radius behavior until the implementation pass supplies the R-dependent formula.
double lens(double r, double /*R*/, double d) {
    return lens(r, d);
}
void lens_equal_radius_reduction() {
    for (const double r : {10e-6, 100e-6, 1000e-6})
        for (const double ratio : {0., 1., 1.5, 2., 3.}) {
            const auto d = ratio * r;
            const double old = d >= 2 * r ? 0
                                          : 2 * r * r * std::acos(d / (2 * r)) -
                                                .5 * d * std::sqrt(4 * r * r - d * d);
            const auto actual = lens(r, r, d);
            require(std::abs(actual - old) <= (old > 0 ? 1e-12 * old : 1e-30),
                    "general lens must reduce to the original equal-radius formula");
        }
}
void lens_general_branches() {
    constexpr double r = 1e-4, R = 2e-4;
    for (const auto& [d, expected] :
         std::vector<std::pair<double, double>>{{4e-4, 0},
                                                {r + R, 0},
                                                {0, std::numbers::pi * r * r},
                                                {5e-5, std::numbers::pi * r * r},
                                                {R - r, std::numbers::pi * r * r},
                                                {2e-4, 1.4030664396857388e-8}}) {
        for (const bool swap : {false, true}) {
            const auto actual = lens(swap ? R : r, swap ? r : R, d);
            require(std::abs(actual - expected) <= (expected > 0 ? expected * 1e-12 : 1e-30),
                    "general lens external/tangent/concentric/contained/partial branch");
        }
    }
}
void geometry(const fs::path& products, const J& test, double& maximum_error) {
    const auto name = test.at("name").as<std::string>();
    const auto dir = products / name;
    successful(dir);
    const auto ps = opening_polyset(dir);
    require(std::abs(ps.dbu_m - 1e-7) <= 1e-19, "modeled openings require the fine sidecar DBU");
    const auto opening = paths(named(ps, "F.Mask#opening"));
    require(!opening.empty(), "empty opening polygons");
    const auto outline = profile(ps.dbu_m);
    const auto clipped = clip::Intersect(opening, outline, clip::FillRule::NonZero);
    require(area2(clip::Xor(opening, clipped, clip::FillRule::NonZero)) == 0,
            name + ": opening extends outside Profile");
    require(area2(clip::Difference(opening, outline, clip::FillRule::NonZero)) == 0,
            name + ": area outside Profile is nonzero");
    const auto mask = clip::Difference(outline, opening, clip::FillRule::NonZero);
    require(area2(mask) + area2(opening) == area2(outline),
            name + ": exact integer 2A_mask + 2A_opening != 2A_profile");
    require(area2(clip::Union(opening, clip::FillRule::NonZero)) == area2(opening),
            name + ": exported rings still double-count overlapping area");
    const double actual = .5 * static_cast<double>(area2(opening)) * ps.dbu_m * ps.dbu_m;
    const double expected = reference_area(test);
    const double relative = std::abs(actual - expected) / expected;
    maximum_error = std::max(maximum_error, relative);
    std::ostringstream message;
    message << std::setprecision(17) << name << ": measured area=" << actual
            << " m^2, analytic=" << expected << ", relative_error=" << relative
            << ", maximum_measured=" << maximum_error << ", limit=" << tolerance;
    std::cout << message.str() << '\n';
    require(relative <= tolerance, message.str());
    if (test.at("mode").as<std::string>() == "hole") {
        const auto outside = signed_area2(outline);
        require(std::any_of(
                    opening.begin(),
                    opening.end(),
                    [&](const auto& ring) { return (signed_area2({ring}) > 0) != (outside > 0); }),
                "union hole must retain opposite ring orientation");
        const auto center = std::llround(.005 / ps.dbu_m);
        const clip::Paths64 center_box{{{center - 1, center - 1},
                                        {center + 1, center - 1},
                                        {center + 1, center + 1},
                                        {center - 1, center + 1}}};
        require(area2(clip::Intersect(opening, center_box, clip::FillRule::NonZero)) == 0,
                "NonZero union filled the central hole");
    }
}
void contract(const fs::path& products) {
    const auto dir = products / "single";
    successful(dir);
    const auto text = json(dir / "stack.json");
    const auto& mask = named(text.at("layers"), "F.Mask");
    require(mask.at("kind").as<std::string>() == "Patterned",
            "F.Mask kind must be Patterned; baseline still exports Homogenized");
    require(mask.at("material").as<std::string>() == "mask_eq", "mask material");
    const auto& copper = mask.at("copper");
    require(copper.size() == 3 && copper.contains("metal") && copper.contains("role") &&
                copper.contains("polygons") && !copper.contains("orientation"),
            "opening copper must have exactly metal, role, polygons and omit orientation");
    require(copper.at("role").as<std::string>() == "opening", "opening role");
    require(copper.at("metal").as<std::string>() == "air_opening_reg", "fill material");
    require(copper.at("polygons").at("file").as<std::string>() == "board.polyset" &&
                copper.at("polygons").at("layer").as<std::string>() == "F.Mask#opening",
            "opening polygons must use a local sidecar filename and #opening layer");
    const auto ps = polyset(dir);
    require(std::abs(ps.dbu_m - 1e-7) <= 1e-19, "combined polyset requires the fine DBU");
    const std::vector<std::string> expected{
        "F.Mask", "F.Mask#opening", "F.Cu", "Core", "B.Cu", "B.Mask"};
    std::vector<std::string> actual;
    for (const auto& layer : ps.layers)
        actual.push_back(layer.name);
    require(actual == expected, "original polyset layer order changed");
    require(paths(named(ps, "F.Mask")).empty(), "public mask polyset item must remain empty");
    const auto fine = opening_polyset(dir);
    require(fine.layers.size() == expected.size(), "all geometry must share one polyset");
    require(!paths(named(fine, "F.Mask#opening")).empty(), "opening polyset item must be nonempty");

    auto loaded = mesh::load_stack(dir / "stack.json", schema);
    require(bool(loaded), loaded ? "" : "load_stack: " + loaded.error().reason);
    const auto found = std::find_if(loaded.value().layers.begin(),
                                    loaded.value().layers.end(),
                                    [](const auto& layer) { return layer.name == "F.Mask"; });
    require(found != loaded.value().layers.end(), "load_stack omitted F.Mask");
    require(found->kind == "Patterned" && found->material == "mask_eq" && found->copper &&
                found->copper->role == "opening" && found->copper->orientation == "planar" &&
                found->copper->metal == "air_opening_reg" && found->copper->polygons,
            "load_stack must preserve opening/planar/Patterned/mask/fill/polygons");
    require(std::abs(found->thickness - 1e-5) <= 1e-15, "load_stack mask thickness");
    const auto reference = *found->copper->polygons;
    auto written = chipcae::importer::write_stack(loaded.value(), dir / "roundtrip.json");
    require(bool(written), written ? "" : "write_stack: " + written.error().reason);
    auto again = mesh::load_stack(dir / "roundtrip.json", schema);
    require(bool(again), again ? "" : "load_stack roundtrip: " + again.error().reason);
    const auto& original_layers = loaded.value().layers;
    const auto& final_layers = again.value().layers;
    require(original_layers.size() == final_layers.size(), "roundtrip layer count");
    for (std::size_t i = 0; i < final_layers.size(); ++i) {
        const auto& a = original_layers[i];
        const auto& b = final_layers[i];
        require(std::tie(a.name, a.kind, a.material) == std::tie(b.name, b.kind, b.material) &&
                    std::abs(a.thickness - b.thickness) <= 1e-15,
                "roundtrip layer fields");
        if (a.copper) {
            require(b.copper && a.copper->role == b.copper->role &&
                        a.copper->orientation == b.copper->orientation &&
                        a.copper->metal == b.copper->metal && b.copper->polygons &&
                        a.copper->polygons->file == b.copper->polygons->file &&
                        a.copper->polygons->layer == b.copper->polygons->layer,
                    "roundtrip copper fields or polygons reference changed");
        }
    }
    require(reference.file == "board.polyset" && reference.layer == "F.Mask#opening",
            "load_stack polygons reference");
    const auto roundtrip_text = json(dir / "roundtrip.json");
    const auto& roundtrip_copper = named(roundtrip_text.at("layers"), "F.Mask").at("copper");
    require(roundtrip_copper.at("role").as<std::string>() == "opening" &&
                !roundtrip_copper.contains("orientation"),
            "write_stack must retain opening role and omit default orientation");
    std::cout << "load_stack + write_stack + load_stack: opening contract validated\n";
}

using Record = std::tuple<std::string, std::string, std::uint64_t, std::string>;
std::vector<Record> records(const ecad::EcadModel& model) {
    std::vector<Record> result;
    for (const auto& entry : model.report.unsupported)
        result.emplace_back(entry.code, entry.element, entry.line, entry.context);
    return result;
}
bool same_layer(const ecad::EcadLayer& a, const ecad::EcadLayer& b) {
    if (std::tie(a.name, a.material, a.function, a.copper, a.metal) !=
            std::tie(b.name, b.material, b.function, b.copper, b.metal) ||
        std::abs(a.thickness_m - b.thickness_m) > 1e-15 || a.polygons.size() != b.polygons.size())
        return false;
    for (std::size_t i = 0; i < a.polygons.size(); ++i)
        if (a.polygons[i].points != b.polygons[i].points)
            return false;
    return true;
}
void same_model(const ecad::EcadModel& a, const ecad::EcadModel& b) {
    require(a.id == b.id && std::abs(a.dbu_m - b.dbu_m) <= 1e-15 &&
                a.outline.points == b.outline.points && a.layers.size() == b.layers.size() &&
                a.omitted_masks.size() == b.omitted_masks.size() && records(a) == records(b),
            "public model identity, outline, captures or report changed");
    for (std::size_t i = 0; i < a.layers.size(); ++i)
        require(same_layer(a.layers[i], b.layers[i]), "public layer changed: " + a.layers[i].name);
    for (std::size_t i = 0; i < a.omitted_masks.size(); ++i)
        require(a.omitted_masks[i].position == b.omitted_masks[i].position &&
                    same_layer(a.omitted_masks[i].layer, b.omitted_masks[i].layer),
                "public omitted mask changed");
    require(a.vias.empty() && b.vias.empty() && a.via_fractions.empty() &&
                b.via_fractions.empty() && a.components.empty() && b.components.empty(),
            "artwork-only synthetic board acquired vias/components/fractions");
}
ecad::EcadModel read(const fs::path& file) {
    auto result = ecad::read_ipc2581(file);
    require(bool(result), "read_ipc2581: " + result.error);
    return std::move(result.model);
}
void public_chain(ecad::EcadModel& model, const fs::path& map) {
    std::string error;
    require(ecad::restore_solder_masks(model, map, &error), "restore_solder_masks: " + error);
    const auto first = model;
    require(ecad::restore_solder_masks(model, map, &error), "repeated restore: " + error);
    same_model(model, first);
    require(ecad::apply_material_map(model, map, &error), "apply_material_map: " + error);
    require(ecad::validate_mapped_targets(model, &error), "validate_mapped_targets: " + error);
}
void public_compatibility(const fs::path& products) {
    // Deliberately interleave two independent public imports with different source lines.
    // Private-context assertions belong to Phase B after its interface exists.
    auto first = read(products / "single.xml");
    auto other = read(products / "mixed.xml");
    auto disabled = read(products / "single.xml");
    public_chain(first, products / "single/map.json");
    public_chain(other, products / "mixed/map.json");
    public_chain(disabled, products / "single-disabled/map.json");
    same_model(first, disabled);
    auto other_disabled = read(products / "mixed.xml");
    public_chain(other_disabled, products / "mixed-disabled/map.json");
    same_model(other, other_disabled);
    const auto xml = bytes(products / "single.xml");
    const auto position = xml.find("<!-- F1 -->");
    require(position != std::string::npos, "missing independent source marker");
    const auto line =
        1 + static_cast<std::uint64_t>(
                std::count(xml.begin(), xml.begin() + static_cast<std::ptrdiff_t>(position), '\n'));
    require(std::any_of(first.report.unsupported.begin(),
                        first.report.unsupported.end(),
                        [&](const auto& entry) {
                            return entry.element == "StandardPrimitiveRef" && entry.line == line;
                        }),
            "public chain must retain the mask SPR even when mapping includes opening key");
    for (const auto& mask : first.layers)
        if (mask.name.ends_with(".Mask"))
            require(!mask.copper && mask.material == "mask_eq" && mask.polygons.empty() &&
                        mask.metal.empty(),
                    "public mask must remain non-copper with empty polygons and no fill metal");
    const auto out = products / "public-compatibility";
    fs::create_directories(out / "enabled");
    fs::create_directories(out / "disabled");
    std::string error;
    require(
        ecad::to_stack(first, out / "enabled/stack.json", out / "enabled/board.polyset", &error),
        "public enabled-map to_stack: " + error);
    require(ecad::to_stack(
                disabled, out / "disabled/stack.json", out / "disabled/board.polyset", &error),
            "public disabled-map to_stack: " + error);
    for (const auto* filename : {"stack.json", "board.polyset"})
        require(bytes(out / "enabled" / filename) == bytes(out / "disabled" / filename),
                std::string("public-chain byte compatibility: ") + filename);
    const auto exported = json(out / "enabled/stack.json");
    require(named(exported.at("layers"), "F.Mask").at("kind").as<std::string>() == "Homogenized",
            "public chain acquired opening behavior");
    require(polyset(out / "enabled").layers.size() == first.layers.size(),
            "public writer added private opening layer");
    auto loaded = mesh::load_stack(out / "enabled/stack.json", schema);
    require(bool(loaded), loaded ? "" : "public stack: " + loaded.error().reason);
    std::cout << "public read/restore/map/validate/write compatibility validated\n";
}
std::set<std::uint64_t> source_lines(const fs::path& file, const std::vector<std::string>& labels) {
    std::set<std::uint64_t> result;
    std::istringstream input(bytes(file));
    std::string line;
    std::uint64_t number = 0;
    while (std::getline(input, line)) {
        ++number;
        for (const auto& label : labels)
            if (line.find("<!-- " + label + " -->") != std::string::npos)
                result.insert(number);
    }
    require(result.size() == labels.size(), "missing independent source markers");
    return result;
}
clip::Paths64 paths(const std::vector<ecad::Polygon>& polygons) {
    clip::Paths64 result;
    for (const auto& polygon : polygons) {
        clip::Path64 ring;
        for (const auto& p : polygon.points)
            ring.emplace_back(p[0], p[1]);
        result.push_back(std::move(ring));
    }
    return result;
}
ecad::EcadModel private_read(const fs::path& file,
                             ecad::detail::SoldermaskOpeningContext& context) {
    auto imported = ecad::detail::read_ipc2581_openings(file, context);
    require(bool(imported), "private read: " + imported.error);
    require(std::abs(imported.model.dbu_m - 1e-6) <= 1e-18, "public model DBU changed");
    return std::move(imported.model);
}
void private_restore(ecad::EcadModel& model,
                     const fs::path& map,
                     ecad::detail::SoldermaskOpeningContext& context) {
    std::string error;
    require(ecad::detail::restore_solder_masks_openings(model, map, context, &error), error);
    const auto first = model;
    require(ecad::detail::restore_solder_masks_openings(model, map, context, &error), error);
    same_model(first, model);
    require(ecad::apply_material_map(model, map, &error), error);
    require(ecad::detail::validate_mapped_targets_openings(model, context, &error), error);
}
void boolean_results_discard_degenerate_rings() {
    const clip::Path64 outer{{0, 0}, {10, 0}, {10, 10}, {0, 10}};
    const clip::Path64 hole{{2, 2}, {2, 8}, {8, 8}, {8, 2}};
    const clip::Paths64 results{{},
                                {{0, 0}},
                                {{0, 0}, {1, 1}},
                                {{0, 0}, {1, 1}, {2, 2}},
                                {{0, 0}, {1, 0}, {0, 1}},
                                outer,
                                hole};
    const auto polygons = ecad::detail::polygons_from_paths(results);
    require(polygons.size() == 2, "boolean results retained a short or sub-DBU-area ring");
    const auto converted = paths(polygons);
    require(converted == clip::Paths64{outer, hole},
            "boolean conversion changed valid rings, their winding or stable order");
    require(signed_area2(converted) == 128, "boolean conversion lost the hole winding");
}
void private_profile_fine_coordinates(const fs::path& products) {
    ecad::detail::SoldermaskOpeningContext reference;
    auto centered = private_read(products / "single.xml", reference);
    const clip::Paths64 outline{{{4, 0}, {100004, 0}, {100004, 100000}, {4, 100000}}};
    for (const auto& [side, center] :
         std::vector<std::pair<std::string, std::int64_t>>{{"left", 4}, {"right", 100004}}) {
        auto circle = paths(reference.layers.at("F.Mask").openings);
        for (auto& ring : circle)
            for (auto& point : ring)
                point.x += center - 50000;
        const auto expected = clip::Intersect(circle, outline, clip::FillRule::NonZero);
        for (const std::string winding : {"", "-clockwise"}) {
            ecad::detail::SoldermaskOpeningContext context;
            const auto file = products / ("fine-profile-" + side + winding + ".xml");
            auto model = private_read(file, context);
            same_model(model, read(file));
            const auto actual = paths(context.layers.at("F.Mask").openings);
            require(!actual.empty(), "fine Profile clipping removed the entire opening");
            require(area2(clip::Xor(expected, actual, clip::FillRule::NonZero)) == 0,
                    side + winding + ": Profile clipping changed the source geometry");
            require(area2(clip::Difference(actual, outline, clip::FillRule::NonZero)) == 0,
                    side + winding + ": opening extends beyond source Profile");
        }
    }
}
void private_contract(const fs::path& products) {
    ecad::detail::SoldermaskOpeningContext context;
    auto model = private_read(products / "single.xml", context);
    same_model(model, read(products / "single.xml"));
    const auto lines = source_lines(products / "single.xml", {"F1"});
    require(context.layers.at("F.Mask").opening_lines == lines, "private source line provenance");
    private_restore(model, products / "single/map.json", context);
    const auto& opening = context.layers.at("F.Mask");
    require(opening.enabled && opening.fill_material == "air_opening_reg" &&
                !opening.openings.empty(),
            "private opening was not enabled with explicit fill");
    require(!context.layers.contains("B.Mask"), "empty back face acquired opening geometry");
    auto disabled = read(products / "single.xml");
    public_chain(disabled, products / "single-disabled/map.json");
    std::erase_if(disabled.report.unsupported, [&](const auto& entry) {
        return entry.element == "StandardPrimitiveRef" && lines.contains(entry.line);
    });
    same_model(model, disabled);
    for (const auto& layer : model.layers)
        if (layer.name.ends_with(".Mask"))
            require(!layer.copper && layer.polygons.empty() && layer.metal.empty(),
                    "public mask must not carry private geometry or fill");
    const auto root = products / "private-contract";
    const auto dir = root / "single";
    fs::create_directories(dir);
    std::string error;
    require(ecad::detail::to_stack_openings(
                model, context, dir / "stack.json", dir / "board.polyset", &error),
            error);
    std::ofstream(dir / "exit.txt") << '0';
    std::ofstream(dir / "stderr.txt");
    contract(root);
    const auto ps = opening_polyset(dir);
    require(area2(clip::Xor(paths(named(ps, "F.Mask#opening")),
                            paths(opening.openings),
                            clip::FillRule::NonZero)) == 0,
            "private writer changed context geometry");
    const auto geometry = paths(opening.openings);
    const auto outline = profile(context.dbu_m);
    require(area2(clip::Difference(geometry, outline, clip::FillRule::NonZero)) == 0,
            "private context geometry exceeds Profile");
    require(area2(clip::Difference(outline, geometry, clip::FillRule::NonZero)) + area2(geometry) ==
                area2(outline),
            "private context integer area conservation");
    require(
        !ecad::detail::to_stack_openings(
            model, context, dir / "missing/stack.json", dir / "missing/board.polyset", &error) &&
            error == "cannot create polyset sidecar",
        "private writer sidecar error path");
    require(!ecad::detail::to_stack_openings(
                model, context, dir / "missing/stack.json", dir / "board.polyset", &error) &&
                error == "cannot create stack JSON",
            "private writer JSON error path");
    std::cout << "private context and direct writer: opening contract + exact symmetric difference "
                 "validated\n";
}
// opening_profile and model.outline both collect a single Profile contour.
// This is an existing limitation; these tests do not change multi-contour behavior.
void check_opening_output(const fs::path& dir, bool enabled) {
    const auto document = json(dir / "stack.json");
    bool opening_role = false;
    for (const auto& layer : document.at("layers").array_range())
        if (layer.at("name").as<std::string>() == "F.Mask" && layer.contains("copper")) {
            const auto& copper = layer.at("copper");
            opening_role =
                copper.contains("role") && copper.at("role").as<std::string>() == "opening";
            if (enabled)
                require(layer.at("kind").as<std::string>() == "Patterned" &&
                            copper.at("metal").as<std::string>() == "air_opening_reg",
                        "unique capture must export Patterned opening with mapped fill");
        }
    require(opening_role == enabled, "unexpected F.Mask opening role");
    const auto ps = polyset(dir);
    bool nonempty = false;
    for (const auto& layer : ps.layers) {
        if (layer.name == "F.Mask#opening")
            nonempty = !layer.coordinates.empty();
        // Extreme coordinates must never reach the small-board int64 area helper.
        for (const auto coordinate : layer.coordinates)
            require(coordinate >= clip::MIN_COORD && coordinate <= clip::MAX_COORD,
                    "exported vertex exceeds Clipper2 coordinate range");
    }
    require(nonempty == enabled, "unexpected F.Mask#opening geometry");
}
void write_opening_output(const fs::path& dir,
                          const ecad::EcadModel& model,
                          const ecad::detail::SoldermaskOpeningContext& context) {
    fs::create_directories(dir);
    std::string error;
    require(ecad::detail::to_stack_openings(
                model, context, dir / "stack.json", dir / "board.polyset", &error),
            error);
}
void duplicate_capture_names_do_not_enable_openings(const fs::path& products) {
    ecad::detail::SoldermaskOpeningContext original_context;
    const auto original = private_read(products / "single.xml", original_context);
    for (const bool duplicate : {false, true}) {
        auto model = original;
        auto context = original_context;
        if (duplicate) {
            const auto capture =
                std::find_if(model.omitted_masks.begin(),
                             model.omitted_masks.end(),
                             [](const auto& mask) { return mask.layer.name == "F.Mask"; });
            require(capture != model.omitted_masks.end(), "missing F.Mask capture");
            const auto copy = *capture;
            model.omitted_masks.push_back(copy);
        }
        std::string error;
        require(ecad::detail::restore_solder_masks_openings(
                    model, products / "single/map.json", context, &error),
                error);
        const auto& opening = context.layers.at("F.Mask");
        require(opening.enabled == !duplicate &&
                    opening.fill_material == (duplicate ? "" : "air_opening_reg"),
                "duplicate captures must leave every opening disabled and unfilled");
        require(ecad::apply_material_map(model, products / "single/map.json", &error), error);
        const auto dir = products / (duplicate ? "duplicate-capture" : "unique-capture");
        write_opening_output(dir, model, context);
        check_opening_output(dir, !duplicate);
    }
}
void template_translation_clipper2_limit(const fs::path& products) {
    ecad::detail::SoldermaskOpeningContext normal_context;
    auto normal = private_read(products / "single.xml", normal_context);
    private_restore(normal, products / "single/map.json", normal_context);
    require(normal_context.layers.at("F.Mask").enabled &&
                normal_context.layers.at("F.Mask").fill_material == "air_opening_reg",
            "normal-size control must enable openings");
    const auto normal_dir = products / "translation-normal";
    write_opening_output(normal_dir, normal, normal_context);
    check_opening_output(normal_dir, true);
    constexpr double dbu = 1e-7, radius_m = 100e-6;
    // 16384 grid units exceeds double ULP and XML round-trip error at MAX_COORD.
    const double center_grid = static_cast<double>(clip::MAX_COORD) + 16384.;
    const double center_mm = center_grid * dbu * 1e3;
    require(std::isfinite(center_mm) && std::isfinite(radius_m) && radius_m > 0 &&
                center_grid + radius_m / dbu >= static_cast<double>(clip::MAX_COORD) &&
                center_mm * 1e-3 / normal.dbu_m <
                    static_cast<double>(std::numeric_limits<std::int64_t>::max()),
            "limit fixture must be finite, outside Clipper2 and safe on public integer grid");
    for (const auto axis : {0, 1})
        for (const auto sign : {-1, 1}) {
            auto xml = bytes(products / "single.xml");
            const auto start = xml.find("<Location");
            const auto end = xml.find("/>", start);
            require(start != std::string::npos && end != std::string::npos,
                    "missing single pad location");
            std::ostringstream location;
            location << std::setprecision(std::numeric_limits<double>::max_digits10)
                     << "<Location x=\"" << (axis == 0 ? sign * center_mm : 5.) << "\" y=\""
                     << (axis == 1 ? sign * center_mm : 5.) << "\"/>";
            xml.replace(start, end + 2 - start, location.str());
            const auto name = "translation-" + std::to_string(axis) + "-" + std::to_string(sign);
            const auto file = products / (name + ".xml");
            std::ofstream(file) << xml;
            const auto lines = source_lines(file, {"F1"});
            ecad::detail::SoldermaskOpeningContext context;
            auto model = private_read(file, context);
            private_restore(model, products / "single/map.json", context);
            require(std::any_of(model.report.unsupported.begin(),
                                model.report.unsupported.end(),
                                [&](const auto& entry) {
                                    return entry.element == "StandardPrimitiveRef" &&
                                           lines.contains(entry.line);
                                }),
                    "out-of-range SPR was consumed");
            const auto& refs = context.spr_references.at(*lines.begin());
            require(refs.size() == 1 && !refs.front().consumed && refs.front().layer.empty(),
                    "out-of-range source reference became a modeled candidate");
            for (const auto& [name, opening] : context.layers)
                require(!opening.enabled && opening.fill_material.empty() &&
                            opening.openings.empty(),
                        "out-of-range translation retained an opening candidate: " + name);
            const auto dir = products / name;
            write_opening_output(dir, model, context);
            check_opening_output(dir, false);
        }
}
void private_writer_grid_validation(const fs::path& products) {
    ecad::detail::SoldermaskOpeningContext context;
    auto model = private_read(products / "single.xml", context);
    private_restore(model, products / "single/map.json", context);
    const auto dir = products / "invalid-grid";
    fs::create_directories(dir);
    const auto stack = dir / "stack.json", sidecar = dir / "board.polyset";
    for (const double invalid : {0.0,
                                 -1e-7,
                                 std::numeric_limits<double>::infinity(),
                                 std::numeric_limits<double>::quiet_NaN(),
                                 3e-7,
                                 2e-6,
                                 1e-30}) {
        context.dbu_m = invalid;
        std::string error;
        require(!ecad::detail::to_stack_openings(model, context, stack, sidecar, &error),
                "writer accepted a nonpositive, nonfinite, nonintegral or excessive DBU ratio");
        require(!error.empty(), "invalid grid requires an error explanation");
        require(!fs::exists(stack) && !fs::exists(sidecar),
                "invalid grid must fail before writing either output");
    }
    context.dbu_m = 1e-7;
    auto copper = std::find_if(
        model.layers.begin(), model.layers.end(), [](const auto& layer) { return layer.copper; });
    require(copper != model.layers.end() && !copper->polygons.empty(), "copper grid fixture");
    for (const auto extreme :
         {std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max()}) {
        copper->polygons.front().points.front()[0] = extreme;
        std::string error;
        require(!ecad::detail::to_stack_openings(model, context, stack, sidecar, &error),
                "writer accepted integer coordinate multiplication overflow");
        require(!fs::exists(stack) && !fs::exists(sidecar),
                "coordinate overflow must fail before writing either output");
    }
    std::cout << "private writer rejects invalid DBU ratios and coordinate overflow\n";
}
void private_disabled(const fs::path& products) {
    for (const auto& name :
         {"single-disabled", "no-restore", "outside", "no-pad", "unsupported", "forward"}) {
        const auto source_name = std::string(name) == "single-disabled" ? "single" : name;
        ecad::detail::SoldermaskOpeningContext context;
        auto model = private_read(products / (std::string(source_name) + ".xml"), context);
        auto baseline = read(products / (std::string(source_name) + ".xml"));
        same_model(model, baseline);
        std::string error;
        const auto map = products / name / "map.json";
        require(ecad::detail::restore_solder_masks_openings(model, map, context, &error), error);
        require(ecad::restore_solder_masks(baseline, map, &error), error);
        same_model(model, baseline);
        for (const auto& [layer, opening] : context.layers)
            require(!opening.enabled && opening.fill_material.empty(),
                    "disabled context enabled: " + layer);
        if (std::string(name) == "outside")
            require(context.layers.at("F.Mask").openings.empty(),
                    "fully clipped candidate survived");
    }
    // Restoration may occur before the opt-in key is supplied. The second call must
    // enable already-restored masks even though public restoration returns early.
    ecad::detail::SoldermaskOpeningContext context;
    auto model = private_read(products / "single.xml", context);
    std::string error;
    require(ecad::detail::restore_solder_masks_openings(
                model, products / "single-disabled/map.json", context, &error),
            error);
    const auto count = model.layers.size();
    require(ecad::detail::restore_solder_masks_openings(
                model, products / "single/map.json", context, &error),
            error);
    require(context.layers.at("F.Mask").enabled && model.layers.size() == count,
            "repeated restoration failed to enable existing mask");
}
void private_isolation(const fs::path& products) {
    ecad::detail::SoldermaskOpeningContext first, second;
    auto a = private_read(products / "single.xml", first);
    auto b = private_read(products / "back-only.xml", second);
    private_restore(b, products / "back-only/map.json", second);
    private_restore(a, products / "single/map.json", first);
    require(first.layers.size() == 1 && first.layers.at("F.Mask").enabled &&
                first.layers.at("F.Mask").fill_material == "air_opening_reg" &&
                first.layers.at("F.Mask").opening_lines ==
                    source_lines(products / "single.xml", {"F1"}),
            "first context changed during interleaved import");
    require(second.layers.size() == 1 && second.layers.at("B.Mask").enabled &&
                second.layers.at("B.Mask").fill_material == "other_fill" &&
                second.layers.at("B.Mask").opening_lines ==
                    source_lines(products / "back-only.xml", {"B1"}),
            "second context contains another import's layers, lines or fill");
    auto reused = private_read(products / "back-only.xml", first);
    private_restore(reused, products / "back-only/map.json", first);
    same_model(reused, b);
    require(first.layers.size() == 1 && !first.layers.contains("F.Mask") &&
                first.layers.at("B.Mask").fill_material == "other_fill",
            "sequential context reuse retained stale state");
    ecad::detail::SoldermaskOpeningContext fine;
    auto shifted = private_read(products / "fine-center.xml", fine);
    private_restore(shifted, products / "fine-center/map.json", fine);
    ecad::detail::SoldermaskOpeningContext normal;
    auto centered = private_read(products / "single.xml", normal);
    auto expected = paths(normal.layers.at("F.Mask").openings);
    const auto displacement = std::llround(3.00005 * 1e-3 / fine.dbu_m) - 50000;
    require(displacement == -19999, "test center must round at the fine grid");
    for (auto& ring : expected)
        for (auto& p : ring)
            p.x += displacement;
    require(area2(clip::Xor(
                expected, paths(fine.layers.at("F.Mask").openings), clip::FillRule::NonZero)) == 0,
            "opening center was rounded to coarse model DBU before fine generation");
    std::cout << "sequential/interleaved context isolation and fine source center validated\n";
}

void all_cli_stacks_load(const fs::path& products) {
    std::size_t loaded_count = 0;
    std::vector<std::string> failures;
    for (const auto& entry : fs::directory_iterator(products)) {
        const auto file = entry.path() / "stack.json";
        if (!entry.is_directory() || !fs::exists(file))
            continue;
        auto loaded = mesh::load_stack(file, schema);
        if (!loaded)
            failures.push_back(entry.path().filename().string() + ": " + loaded.error().reason);
        else
            ++loaded_count;
    }
    std::cout << "load_stack accepted " << loaded_count << " generated CLI stacks\n";
    require(loaded_count >= 20, "too few real CLI stack products for contract validation");
    std::string message;
    for (const auto& failure : failures)
        message += "\n" + failure;
    require(failures.empty(), "load_stack rejected CLI products:" + message);
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--validate-stack") {
        auto loaded = mesh::load_stack(argv[2], schema);
        if (!loaded) {
            std::cerr << "load_stack: " << loaded.error().reason << '\n';
            return 1;
        }
        std::size_t openings = 0;
        for (const auto& layer : loaded.value().layers)
            if (layer.copper && layer.copper->role == "opening") {
                if (layer.kind != "Patterned" || layer.copper->orientation != "planar" ||
                    !layer.copper->polygons || layer.copper->metal != "air_opening_reg")
                    return 1;
                ++openings;
            }
        const auto document = json(argv[2]);
        for (const auto& layer : loaded.value().layers)
            if (layer.copper && layer.copper->role == "opening") {
                const auto ps =
                    polyset(fs::path(argv[2]).parent_path(), layer.copper->polygons->file);
                clip::Path64 outline;
                for (const auto& p : document.at("outline").at("polygon").array_range())
                    outline.emplace_back(std::llround(p.at(0).as<double>() / ps.dbu_m),
                                         std::llround(p.at(1).as<double>() / ps.dbu_m));
                const auto opening = paths(named(ps, layer.copper->polygons->layer));
                const auto mask = clip::Difference({outline}, opening, clip::FillRule::NonZero);
                if (area2(mask) + area2(opening) != area2({outline}) ||
                    area2(clip::Difference(opening, {outline}, clip::FillRule::NonZero)) != 0)
                    return 1;
            }
        std::cout << "real-board exact integer area conservation validated\n";
        std::cout << "load_stack accepted real-board stack; opening layers=" << openings << '\n';
        return openings == 2 ? 0 : 1;
    }
    if (argc > 2) {
        std::cerr << "expected at most one CTest product directory argument\n";
        return 1;
    }
    const fs::path products = argc == 2 ? argv[1] : "products";
    int failures = 0;
    auto test = [&](const std::string& name, const std::function<void()>& run) {
        try {
            run();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    };
    test("public_entrypoints_remain_compatible", [&] { public_compatibility(products); });
    test("load_stack_all_CLI_outputs", [&] { all_cli_stacks_load(products); });
    test("boolean_results_discard_degenerate_rings", boolean_results_discard_degenerate_rings);
    test("private_profile_fine_coordinates", [&] { private_profile_fine_coordinates(products); });
    test("private_context_contract", [&] { private_contract(products); });
    test("lens_equal_radius_reduction", lens_equal_radius_reduction);
    test("lens_general_branches", lens_general_branches);
    test("template_translation_clipper2_limit",
         [&] { template_translation_clipper2_limit(products); });
    test("duplicate_capture_names_do_not_enable_openings",
         [&] { duplicate_capture_names_do_not_enable_openings(products); });
    test("private_writer_grid_validation", [&] { private_writer_grid_validation(products); });
    test("private_disabled_and_repeated_restore", [&] { private_disabled(products); });
    test("private_context_isolation", [&] { private_isolation(products); });
    test("opening_contract_roundtrip", [&] { contract(products); });
    double maximum = -1;
    test("source_manifest_available", [&] {
        const auto manifest = json(products / "manifest.json");
        require(std::count_if(manifest.array_range().begin(),
                              manifest.array_range().end(),
                              [](const auto& entry) {
                                  return entry.at("name").template as<std::string>().starts_with(
                                      "scan-");
                              }) == 15,
                "the 3 radii x 5 distances scan must contain all 15 cases");
        require(std::count_if(manifest.array_range().begin(),
                              manifest.array_range().end(),
                              [](const auto& entry) {
                                  return entry.at("name").template as<std::string>() ==
                                         "unequal-radii";
                              }) == 1,
                "manifest must contain the unequal-radii geometry acceptance");
        std::size_t checked_scans = 0;
        for (const auto& entry : manifest.array_range()) {
            const auto name = entry.at("name").as<std::string>();
            if (name.starts_with("scan-")) {
                test("geometry_" + name, [&] {
                    geometry(products, entry, maximum);
                    ++checked_scans;
                });
            } else if (!entry.at("circles").empty() && name != "two-faces" && name != "back-only" &&
                       name != "one-face" && name != "unknown-fill" && name != "duplicate-key") {
                test("geometry_" + name, [&] { geometry(products, entry, maximum); });
            }
        }
        require(checked_scans == 15, "all 15 scan cases must pass measured area checks");
    });
    if (maximum >= 0)
        std::cout << "maximum measured area relative error=" << std::setprecision(17) << maximum
                  << "; acceptance limit=" << tolerance << '\n';
    else
        std::cout << "area error unavailable: no opening geometry was exported\n";
    std::cout << failures << " failing acceptance cases\n";
    return failures ? 1 : 0;
}
