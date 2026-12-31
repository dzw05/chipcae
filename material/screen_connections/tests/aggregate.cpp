#include <algorithm>
#include <chipcae/material/screen_connections/v1.hpp>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <string>
#if defined(__APPLE__)
#include <sys/time.h>
#endif
#if defined(__APPLE__) || defined(__linux__)
#include <sys/resource.h>
#endif
using namespace chipcae::material::screen_connections;
namespace {
int failures = 0;
std::set<std::string> executed;
void check(bool value, const std::string& name) {
    if (!value) {
        ++failures;
        std::cerr << "FAIL " << name << '\n';
    }
}
// Darwin reports bytes; Linux reports KiB. Keep the existing whole-KiB field.
constexpr long rss_kib(long raw, bool bytes) {
    return bytes ? raw / 1024 : raw;
}
std::optional<long> peak_rss_kib() {
#if defined(__APPLE__) || defined(__linux__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0 || usage.ru_maxrss < 0)
        return std::nullopt;
#if defined(__APPLE__)
    return rss_kib(usage.ru_maxrss, true);
#else
    return rss_kib(usage.ru_maxrss, false);
#endif
#else
    return std::nullopt;
#endif
}
// Independent exact rectangular partition integration. No production geometry calls.
double area(const std::vector<RectV1>& rects, RectV1 cell) {
    std::vector<double> xs{cell.x0, cell.x1}, ys{cell.y0, cell.y1};
    for (const auto& r : rects) {
        xs.push_back(std::clamp(r.x0, cell.x0, cell.x1));
        xs.push_back(std::clamp(r.x1, cell.x0, cell.x1));
        ys.push_back(std::clamp(r.y0, cell.y0, cell.y1));
        ys.push_back(std::clamp(r.y1, cell.y0, cell.y1));
    }
    std::sort(xs.begin(), xs.end());
    std::sort(ys.begin(), ys.end());
    double sum = 0;
    for (std::size_t i = 1; i < xs.size(); ++i)
        for (std::size_t j = 1; j < ys.size(); ++j) {
            const double x = (xs[i - 1] + xs[i]) / 2, y = (ys[j - 1] + ys[j]) / 2;
            if (std::any_of(rects.begin(), rects.end(), [&](auto r) {
                    return x > r.x0 && x < r.x1 && y > r.y0 && y < r.y1;
                }))
                sum += (xs[i] - xs[i - 1]) * (ys[j] - ys[j - 1]);
        }
    return sum;
}
InputV1 base() {
    InputV1 in;
    in.model.dbu_m = 1;
    for (unsigned i = 0; i < 4; ++i) {
        chipcae::geometry::ecad::EcadLayer layer;
        layer.name = "L" + std::to_string(i);
        layer.material = "Cu";
        layer.thickness_m = 1;
        in.model.layers.push_back(layer);
    }
    chipcae::geometry::ecad::Via via;
    via.id = "V1";
    via.padstack = "P1";
    via.start_layer = "L0";
    via.end_layer = "L2";
    via.dielectric_layers = {1};
    via.parse_index = 7;
    via.plating_source = "synthetic";
    via.plating_reference = "fixture:7";
    in.model.vias.push_back(via);
    in.features.push_back({"V1", 0, 2, {{0, 0, 1, 2}}, true, true});
    return in;
}
void run(const std::string& name,
         InputV1 in,
         std::vector<std::string> connections,
         double through,
         double residual,
         double added,
         std::optional<double> g) {
    check(executed.insert(name).second, name + " unique execution");
    const auto r = assess_v1(in);
    check(r.accepted, name + " accepted");
    check(r.connections == connections, name + " topology");
    check(r.connection_sources.size() == r.connections.size(), name + " source count");
    for (std::size_t i = 0; i < r.connections.size() && i < r.connection_sources.size(); ++i)
        check(r.connection_sources[i] == r.connections[i] + "/P1/7/synthetic/fixture:7",
              name + " connection-specific source");
    check(r.duplicate_contributions == 0, name + " no duplicate contributions");
    check(!r.eligible, name + " ineligible without formal signoff");
    check(r.equivalence == "UNVERIFIED" && !r.owner.empty() && !r.criterion.empty(),
          name + " missing evidence provenance");
    check(r.source == "V1/P1/7/synthetic/fixture:7", name + " retained source");
    auto layers = [&](const std::vector<double>& v, double expected, const char* label) {
        check(v.size() == 3, name + " " + label + " layer count");
        for (std::size_t k = 0; k < v.size() && k < 3; ++k) {
            const bool active =
                std::any_of(in.features.begin(), in.features.end(), [&](const auto& f) {
                    return k >= f.first && k < f.last;
                });
            check(v[k] == (active ? expected : 0),
                  name + " " + label + " layer=" + std::to_string(k));
        }
    };
    for (std::size_t k = 0; k < 3; ++k) {
        std::vector<RectV1> all, proven;
        for (const auto& f : in.features) {
            if (k < f.first || k >= f.last)
                continue;
            all.insert(all.end(), f.copper.begin(), f.copper.end());
            if (std::find(connections.begin(), connections.end(), f.id) != connections.end())
                proven.insert(proven.end(), f.copper.begin(), f.copper.end());
        }
        const RectV1 domain{0, 0, 2, 2};
        const double reference = area(proven, domain);
        auto combined = proven;
        combined.insert(combined.end(), in.projected.begin(), in.projected.end());
        if (k < r.through_area.size() && k < r.residual_area.size() && k < r.added_area.size()) {
            check(std::abs(r.through_area[k] - reference) <= 1e-10, name + " union through");
            check(std::abs(r.residual_area[k] - (area(all, domain) - reference)) <= 1e-10,
                  name + " union residual");
            check(std::abs(r.added_area[k] -
                           (area(combined, domain) - area(in.projected, domain))) <= 1e-10,
                  name + " union added");
        }
    }
    layers(r.through_area, through, "through");
    layers(r.residual_area, residual, "residual");
    layers(r.added_area, added, "added");
    check(r.conductance.has_value() == g.has_value(), name + " conductance presence");
    if (g && r.conductance)
        check(std::abs(*g - *r.conductance) <= 1e-10 + 5.5e-6 * std::abs(*g), name + " analytic G");
    const auto n = static_cast<std::size_t>(in.nx) * in.ny * 3;
    check(r.cell_volumes.size() == n, name + " volume count");
    for (unsigned i = 0; i < in.nx; ++i)
        for (unsigned j = 0; j < in.ny; ++j)
            for (unsigned k = 0; k < 3; ++k) {
                const auto index = (static_cast<std::size_t>(i) * in.ny + j) * 3 + k;
                if (index >= r.cell_volumes.size())
                    continue;
                std::vector<RectV1> active;
                for (const auto& f : in.features)
                    if (k >= f.first && k < f.last)
                        active.insert(active.end(), f.copper.begin(), f.copper.end());
                const double ref = area(active,
                                        {2.0 * i / in.nx,
                                         2.0 * j / in.ny,
                                         2.0 * (i + 1) / in.nx,
                                         2.0 * (j + 1) / in.ny}) *
                                   in.model.layers[k].thickness_m;
                check(ref == 0 ? r.cell_volumes[index] == 0
                               : std::abs(r.cell_volumes[index] - ref) / ref <= 1e-12,
                      name + " volume cell=" + std::to_string(index));
            }
}
void reject(const std::string& name, InputV1 in, const std::string& reason = {}) {
    check(executed.insert(name).second, name + " unique execution");
    auto r = assess_v1(in);
    check(!r.accepted && !r.error.empty(), name + " explicit rejection");
    check(!r.conductance, name + " no fabricated G");
    if (!reason.empty())
        check(r.error == reason, name + " rejection reason");
}
} // namespace
int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--rss-units") {
        check(rss_kib(2048, true) == 2, "darwin-bytes-to-kib");
        check(rss_kib(2048, false) == 2048, "linux-kib-unchanged");
        check(rss_kib(1023, true) == 0, "darwin-whole-kib");
        check(rss_kib(0, false) == 0 && rss_kib(0, true) == 0, "zero");
        check(rss_kib(std::numeric_limits<long>::max(), true) ==
                  std::numeric_limits<long>::max() / 1024,
              "darwin-no-overflow");
        std::cout << "rss_unit_fixtures failures=" << failures << '\n';
        return failures == 0 ? 0 : 1;
    }
    if (argc != 1)
        return 1;
    const auto start = std::chrono::steady_clock::now();
    run("continuous", base(), {"V1"}, 2, 0, 2, 4);
    auto in = base();
    in.features[0].copper = {{0, 0, 0.5, 2}, {1, 0, 1.5, 2}};
    run("equal-volume-gap", in, {}, 0, 2, 0, std::nullopt);
    in.features[0].copper = {{0.75, 0.5, 1.75, 1.5}, {0, 0, 0.5, 2}};
    run("equal-volume-island", in, {}, 0, 2, 0, std::nullopt);
    for (unsigned first = 0; first < 2; ++first) {
        in = base();
        in.features[0].first = first;
        in.features[0].last = first + 1;
        in.length = 1;
        in.model.vias[0].dielectric_layers.clear();
        in.model.vias[0].start_layer = "L" + std::to_string(first);
        in.model.vias[0].end_layer = "L" + std::to_string(first + 1);
        run("equal-length-layer-" + std::to_string(first), in, {"V1"}, 2, 0, 2, 8);
        in.features[0].upper_contact = false;
        run("contact-only-absent-" + std::to_string(first), in, {}, 0, 2, 0, std::nullopt);
        in.features[0].upper_contact = std::nullopt;
        run("contact-only-unknown-" + std::to_string(first), in, {}, 0, 2, 0, std::nullopt);
    }
    in = base();
    in.projected = {{0, 0, 1, 2}};
    in.features[0].copper = {{1, 0, 1.5, 1e-16}};
    const auto tiny = assess_v1(in);
    check(tiny.accepted && tiny.added_area.size() == 3, "tiny remainder accepted");
    if (tiny.added_area.size() == 3)
        check(tiny.added_area[0] > 0 && std::abs(tiny.added_area[0] - 5e-17) <= 5e-29,
              "tiny positive unprojected remainder");
    in = base();
    in.features.push_back({"unproven", 0, 2, {{1.5, 0, 2, 1e-16}}, false, false});
    executed.insert("mixed-tiny-positive-residual");
    const auto mixed = assess_v1(in);
    check(mixed.accepted && mixed.residual_area.size() == 3, "mixed residual accepted");
    if (mixed.residual_area.size() == 3)
        for (std::size_t k = 0; k < 2; ++k)
            check(mixed.residual_area[k] > 0 && std::abs(mixed.residual_area[k] - 5e-17) <= 5e-29,
                  "mixed tiny positive residual layer=" + std::to_string(k));
    in = base();
    in.features[0].copper = {{0, 0, 1e-15, 1e-15}};
    in.conductivity = in.length = 1e-300;
    executed.insert("scaled-representable-conductance");
    const auto scaled = assess_v1(in);
    check(scaled.accepted && scaled.conductance && *scaled.conductance > 0 &&
              std::abs(*scaled.conductance - 1e-30) <= 1e-42,
          "scaled representable conductance 1e-30");
    in.length = 1;
    reject("unrepresentable-conductance", in, "conductance underflow");
    in = base();
    in.features[0].copper = {{0, 0, 1e-200, 1e-200}};
    in.conductivity = 1e200;
    in.length = 1;
    reject("connected-area-underflow", in, "connection area underflow");
    in = base();
    in.features[0].copper = {{0, 0, 1.5, 2}};
    in.conductivity = std::numeric_limits<double>::max() / 3;
    in.length = 3;
    reject("rounded-numerator-overflow", in, "conductance overflow");
    in = base();
    in.projected = in.features[0].copper;
    run("already-projected-ring", in, {"V1"}, 2, 0, 0, 4);
    in = base();
    auto other = in.features[0];
    other.id = "V2";
    in.features.push_back(other);
    auto matching = in.model.vias[0];
    matching.id = other.id;
    in.model.vias.push_back(matching);
    run("different-id-same-geometry", in, {"V1", "V2"}, 2, 0, 2, 4);
    in = base();
    in.projected = {{0, 0, 0.5, 2}};
    run("partial-overlap-retains-remainder", in, {"V1"}, 2, 0, 1, 4);
    for (unsigned level = 0; level < 5; ++level)
        for (unsigned kind = 0; kind < 3; ++kind) {
            in = base();
            in.nx = 1U << level;
            in.ny = 2U << level;
            if (kind == 0)
                in.features[0].copper.clear();
            if (kind == 2)
                in.features[0].copper = {{0, 0, 2, 2}};
            const double a = kind == 0 ? 0 : kind == 1 ? 2 : 4;
            run("refinement-" + std::to_string(level) + "-" + std::to_string(kind),
                in,
                kind == 0 ? std::vector<std::string>{} : std::vector<std::string>{"V1"},
                a,
                0,
                a,
                kind == 0 ? std::nullopt : std::optional<double>(2 * a));
        }
    in = base();
    in.block_ids = {1, 2};
    run("cross-block", in, {"V1"}, 2, 0, 2, 4);
    in.features[0].copper = {{0, 1, 1, 2}, {0, 0, 1, 1}};
    run("geometry-reordered", in, {"V1"}, 2, 0, 2, 4);
    in = base();
    in.features.push_back(in.features[0]);
    reject("duplicate-id", in);
    in = base();
    std::swap(in.model.vias[0].start_layer, in.model.vias[0].end_layer);
    reject("reverse-layers", in);
    in = base();
    in.block_ids = {2, 1};
    reject("unordered-blocks", in);
    in = base();
    in.block_ids = {1, 1};
    reject("duplicate-blocks", in);
    in = base();
    in.model.layers.clear();
    reject("missing-layers", in);
    in = base();
    in.model.layers[0].material.clear();
    reject("missing-material", in);
    in = base();
    in.model.vias[0].end_layer = "missing";
    reject("missing-layer-reference", in);
    in = base();
    in.volume = -1;
    reject("negative-volume", in);
    for (double v : {std::numeric_limits<double>::quiet_NaN(),
                     std::numeric_limits<double>::infinity(),
                     -std::numeric_limits<double>::infinity(),
                     0.0,
                     -1.0}) {
        in = base();
        in.model.dbu_m = v;
        reject("invalid-unit-" + std::to_string(executed.size()), in);
    }
    in = base();
    in.nx = std::numeric_limits<unsigned>::max();
    in.ny = in.nx;
    reject("count-overflow", in);
    in = base();
    in.projection_version = "projection/unknown";
    reject("wrong-projection-version", in);
    for (unsigned missing = 0; missing < 4; ++missing) {
        in = base();
        in.lock = missing != 0;
        in.signed_checker = missing != 1;
        in.reference = missing != 2;
        in.known_violation = missing == 3;
        const auto r = assess_v1(in);
        const auto name = "assessment-" + std::to_string(missing);
        executed.insert(name);
        check(!r.eligible && r.mapping == (missing == 3 ? "FAIL" : "UNVERIFIED") &&
                  r.discretization == "UNVERIFIED" && r.equivalence == "UNVERIFIED" &&
                  !r.criterion.empty() && !r.owner.empty(),
              name);
    }
    in = base();
    in.features[0].lower_contact = false;
    run("lower-pad-absent", in, {}, 0, 2, 0, std::nullopt);
    in = base();
    in.features[0].lower_contact = std::nullopt;
    run("lower-pad-unknown", in, {}, 0, 2, 0, std::nullopt);
    in = base();
    other = in.features[0];
    other.id = "v1";
    in.features.push_back(other);
    matching = in.model.vias[0];
    matching.id = other.id;
    in.model.vias.push_back(matching);
    run("case-sensitive-identities", in, {"V1", "v1"}, 2, 0, 2, 4);
    in = base();
    // Square annulus: outer 2x2 minus inner 1x1, represented without filling the hole.
    in.features[0].copper = {
        {0, 0, 2, 0.5}, {0, 1.5, 2, 2}, {0, 0.5, 0.5, 1.5}, {1.5, 0.5, 2, 1.5}};
    run("annular-hole", in, {"V1"}, 3, 0, 3, 6);
    in.projected = in.features[0].copper;
    run("annular-hole-projected", in, {"V1"}, 3, 0, 0, 6);
    in.projected = {{0, 0, 2, 0.5}};
    run("annular-hole-partial-overlap", in, {"V1"}, 3, 0, 2, 6);
    in = base();
    other = in.features[0];
    other.id = "distinct";
    other.copper = {{1, 0, 1.5, 2}};
    in.features.push_back(other);
    matching = in.model.vias[0];
    matching.id = other.id;
    in.model.vias.push_back(matching);
    in.model.layers[0].thickness_m = 0.25;
    in.model.layers[1].thickness_m = 2.5;
    run("distinct-parallel-thickness", in, {"V1", "distinct"}, 3, 0, 3, 6);
    in.features[1].first = 1;
    in.features[1].last = 3;
    in.model.vias[1].start_layer = "L1";
    in.model.vias[1].end_layer = "L3";
    in.model.vias[1].dielectric_layers = {2};
    reject("different-overlapping-intervals", in, "unsupported differing connection intervals");
    in.features[0].last = 1;
    in.model.vias[0].end_layer = "L1";
    in.model.vias[0].dielectric_layers.clear();
    reject("separate-intervals", in, "unsupported differing connection intervals");
    in.features[0].upper_contact = false;
    in.features[1].upper_contact = false;
    in.features[1].copper = {{1, 0, 2, 2}};
    run("residual-distinct-intervals", in, {}, 0, 2, 0, std::nullopt);
    in = base();
    in.model.layers.resize(2);
    in.model.vias[0].end_layer = "L1";
    in.features[0].last = 1;
    in.nx = in.ny = std::numeric_limits<unsigned>::max();
    in.model.vias[0].dielectric_layers.clear();
    reject("two-layer-vector-capacity", in, "cell count exceeds vector capacity");
    in = base();
    in.model.vias.clear();
    reject("missing-via-evidence", in);
    in = base();
    in.model.vias[0].id = "unrelated";
    reject("unmatched-via-evidence", in);
    in = base();
    in.model.vias[0].end_layer = "L3";
    in.model.vias[0].dielectric_layers = {1, 2};
    reject("mismatched-feature-span", in);
    for (const auto& indices : std::vector<std::vector<std::size_t>>{{}, {99}, {0}, {1, 1}, {2}}) {
        in = base();
        in.model.vias[0].dielectric_layers = indices;
        reject("invalid-dielectrics-" + std::to_string(executed.size()), in);
    }
    in = base();
    in.model.layers[1].copper = true;
    in.model.vias[0].dielectric_layers.clear();
    run("copper-interior", in, {"V1"}, 2, 0, 2, 4);
    in = base();
    auto unrelated = in.model.vias[0];
    unrelated.id = "unrelated";
    unrelated.plating_reference = "unrelated";
    in.model.vias.insert(in.model.vias.begin(), unrelated);
    run("unrelated-via-first", in, {"V1"}, 2, 0, 2, 4);
    std::reverse(in.model.vias.begin(), in.model.vias.end());
    run("unrelated-via-last", in, {"V1"}, 2, 0, 2, 4);
    in = base();
    in.model.vias.push_back(in.model.vias[0]);
    reject("ambiguous-via-id", in);
    in = base();
    in.conductivity = std::numeric_limits<double>::max();
    reject("conductance-intermediate-overflow", in);
    in = base();
    in.length = std::numeric_limits<double>::min();
    in.conductivity = std::numeric_limits<double>::max() / 4;
    reject("conductance-division-overflow", in);
    in = base();
    in.model.layers[0].thickness_m = std::numeric_limits<double>::max();
    reject("cell-volume-overflow", in);
    check(executed.size() == 79, "coverage manifest: all 79 vectors executed");
    const auto rss = peak_rss_kib();
    std::cout << "vectors=" << executed.size() << " failures=" << failures << " wall_s="
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
              << " peak_rss_kib=";
    if (rss)
        std::cout << *rss;
    else
        std::cout << "unavailable";
    std::cout << " exchange_bytes=0 synthetic_only eligible=false\n";
    return failures == 0 ? 0 : 1;
}
