// SPDX-License-Identifier: Apache-2.0
#include "generate.hpp"

#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace mapping_fixtures {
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
    v = half("shared_edge_bridge");
    v.layout.copper = {rectangle("left", "L0", 0, 0, 2, 2), rectangle("right", "L0", 2, 0, 4, 2)};
    v.observation.bridges = {{"bridge", "L0", "x", true}};
    v.expected.push_back({"connectivity", "bridge", Status::pass, "1"});
    out.push_back(v);
    v = half("crossing_diagonals_union");
    v.layout.copper = {{"plus", "L0", {{0, 0}, {4, 4}, {0, 4}}, {}},
                       {"minus", "L0", {{0, 4}, {4, 0}, {4, 4}}, {}}};
    v.observation.cells = {{12, {0.25, 0.75}, {2.5, 2.5, 2.5}}};
    v.observation.layer_copper_volumes = {12};
    v.expected.push_back({"directionality", "cell/0", Status::unverified, "1", true});
    out.push_back(v);
    v = half("unsupported_slope_evidence");
    v.layout.copper = {{"slope", "L0", {{0, 0}, {4, 3}, {0, 3}}, {}}};
    v.expected = {{"cell_volume", "cell/0", Status::unverified, "m^3", true}};
    out.push_back(v);
    return out;
}

} // namespace mapping_fixtures
