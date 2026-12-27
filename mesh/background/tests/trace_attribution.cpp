#include "chipcae/mesh/background/trace_attribution.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

using namespace chipcae::mesh;
using namespace chipcae::mesh::trace;
namespace {
void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void close(double a, double b) {
    check(std::isfinite(a) && std::abs(a - b) <= 1e-12, "volume mismatch (abs 1e-12)");
}
} // namespace
int main() try {
    StackModel stack;
    auto& layer = stack.layers.emplace_back();
    layer.name = "L1";
    layer.material = "resin";
    layer.thickness = 1;
    layer.copper = CopperSpec{"cu", {}, CopperPolygons{"", "L1"}};
    Polyset poly{.25, {{"L1", {0}, {}}}};
    AttributionInput input;
    for (std::size_t i = 0; i < 8; ++i) {
        input.holes.push_back({"hole" + std::to_string(i), "net", "pad", "L1", "L1", .75});
        const auto x = static_cast<std::int64_t>(8 * i);
        auto& p = poly.layers[0];
        p.coordinates.insert(p.coordinates.end(), {x, 0, x + 4, 0, x + 4, 4, x, 4});
        p.ring_offsets.push_back(static_cast<std::int64_t>(p.coordinates.size() / 2));
        // Clockwise inner boundary: each synthetic via is a square annulus.
        p.coordinates.insert(p.coordinates.end(), {x + 1, 1, x + 1, 3, x + 3, 3, x + 3, 1});
        p.ring_offsets.push_back(static_cast<std::int64_t>(p.coordinates.size() / 2));
        input.rings.push_back({"L1", 2 * i, i});
        input.rings.push_back({"L1", 2 * i + 1, i});
    }
    Grid grid{{0, .5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, {0, 1}, {0, 1}};
    const std::map<std::string, double> k{{"resin", 1}, {"cu", 100}};
    const auto run = [&] {
        auto result =
            map_traces_attributed(stack, poly, {}, k, grid, Kind::diag3, "synthetic", input);
        if (!result)
            throw std::runtime_error(result.error().reason);
        return std::move(result.value());
    };
    const auto plain = map_traces(stack, poly, {}, k, grid, Kind::diag3, "synthetic");
    check(bool(plain), "plain mapping");
    const auto result = run();
    check(result.holes.size() == 8 && result.one_to_many == 1 && result.unassigned_holes == 0 &&
              result.duplicated_holes == 0 && result.repeated_ids == 0,
          "eight hole counts");
    for (const auto& hole : result.holes) {
        close(hole.consumed_m3, .75);
        close(hole.shared_m3, 0);
    }
    check(result.mapping.signature == plain.value().signature &&
              result.mapping.projection.fraction == plain.value().projection.fraction &&
              result.mapping.materials == plain.value().materials &&
              result.mapping.layer_volume == plain.value().layer_volume,
          "diagnostics changed mapping");
    // Keep all eight identity records: hole7 has no ownership, hole0 and hole1
    // both claim ring0. Merely sharing a grid cell must not count as duplicate copper.
    const auto coarse = map_traces_attributed(
        stack, poly, {}, k, Grid{{0, 16}, {0, 1}, {0, 1}}, Kind::diag3, "synthetic", input);
    check(bool(coarse) && coarse.value().one_to_many == 0 && coarse.value().duplicated_holes == 0,
          "disjoint holes sharing one cell");
    auto observed = input;
    observed.rings.clear();
    for (std::size_t i = 0; i < 8; ++i) {
        PolysetLayer shape{"L1", {0}, {}};
        for (std::size_t ring = 2 * i; ring < 2 * i + 2; ++ring) {
            const auto begin = static_cast<std::size_t>(poly.layers[0].ring_offsets[ring]) * 2;
            const auto end = static_cast<std::size_t>(poly.layers[0].ring_offsets[ring + 1]) * 2;
            shape.coordinates.insert(shape.coordinates.end(),
                                     poly.layers[0].coordinates.begin() + begin,
                                     poly.layers[0].coordinates.begin() + end);
            shape.ring_offsets.push_back(static_cast<std::int64_t>(shape.coordinates.size() / 2));
        }
        observed.sources.push_back({std::move(shape), i});
    }
    const auto sources =
        map_traces_attributed(stack, poly, {}, k, grid, Kind::diag3, "synthetic", observed);
    check(bool(sources) &&
              sources.value().mapping.projection.fraction == plain.value().projection.fraction &&
              sources.value().mapping.signature == plain.value().signature,
          "source observers changed formal mapping");
    for (const auto& hole : sources.value().holes)
        close(hole.consumed_m3, .75);
    // The observation pass is checked against the formal pass with the mapping gate
    // (docs/product/screen_revision_criteria/acceptance.md:118), never just overwritten.
    check(sources.value().observer_cells_checked == plain.value().projection.fraction.size() &&
              sources.value().observer_layers_checked == plain.value().layer_volume.size() &&
              std::isfinite(sources.value().observer_max_relative) &&
              sources.value().observer_max_relative <= 1e-12,
          "observation pass not checked against formal mapping");
    check(result.observer_cells_checked == 0 && result.observer_layers_checked == 0,
          "single pass reported an observation comparison");
    {
        // A pre-union source whose edges cross the formal rings on a non-dyadic grid.
        auto skew = observed;
        PolysetLayer shape{"L1", {0}, {}};
        shape.coordinates = {1, 0, 3, 1, 1, 3};
        shape.ring_offsets.push_back(3);
        skew.sources[0] = {std::move(shape), 0};
        const Grid odd{{0, .1, .3, .7, 1.1, 1.3, 16}, {0, .3, .7, 1}, {0, 1}};
        const auto formal = map_traces(stack, poly, {}, k, odd, Kind::diag3, "synthetic");
        const auto skewed =
            map_traces_attributed(stack, poly, {}, k, odd, Kind::diag3, "synthetic", skew);
        check(bool(formal) && bool(skewed) &&
                  skewed.value().mapping.signature == formal.value().signature &&
                  skewed.value().observer_cells_checked ==
                      formal.value().projection.fraction.size() &&
                  skewed.value().observer_max_relative <= 1e-12,
              "skewed observer changed or skipped formal mapping check");
    }
    observed.sources[0].hole = 8;
    check(!map_traces_attributed(stack, poly, {}, k, grid, Kind::diag3, "synthetic", observed),
          "invalid observer owner accepted");
    input.rings.pop_back();
    input.rings.pop_back();
    input.rings.push_back({"L1", 1, 1});
    input.rings.push_back({"L1", 0, 1});
    input.rings.push_back({"L1", 0, 1});
    input.holes[7].id = input.holes[6].id;
    const auto anomaly = run();
    check(anomaly.holes.size() == 8 && anomaly.unassigned_holes == 1 &&
              anomaly.duplicated_holes == 2 && anomaly.repeated_ids == 1 &&
              anomaly.repeated_ring_owners == 1,
          "duplicate/unassigned counts");
    close(anomaly.shared_m3, .75);
    close(anomaly.unowned_m3, .75);
    close(anomaly.holes[1].consumed_m3, 1.5);
    check(anomaly.mapping.signature == plain.value().signature, "anomalies changed mapping");
    input.holes[7].analytic_union_m3.reset();
    std::ostringstream csv;
    check(bool(write_attribution_csv(csv, input, anomaly)), "CSV output");
    const auto text = csv.str();
    check(std::count(text.begin(), text.end(), '\n') == 9 &&
              text.find("UNVERIFIED,UNVERIFIED") != std::string::npos,
          "CSV lost identities or fabricated analytic volume");
    input.rings.push_back({"missing", 0, 0});
    check(!map_traces_attributed(stack, poly, {}, k, grid, Kind::diag3, "synthetic", input),
          "unknown ring accepted");
    input.rings.back() = {"L1", std::numeric_limits<std::size_t>::max(), 0};
    check(!map_traces_attributed(stack, poly, {}, k, grid, Kind::diag3, "synthetic", input),
          "overflowed ring index accepted");
    std::cout
        << "8 holes closed; overlap, repeated identity/association, missing ownership checked\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
