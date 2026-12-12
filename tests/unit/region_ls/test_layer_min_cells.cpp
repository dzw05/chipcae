#include "../../../preview/src/mesh_digest.hpp"
#include "chipcae/mesh/background/tensor_grid.hpp"

#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif

#include <bit>
#include <chrono>
#include <functional>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string_view>

namespace {
using namespace chipcae::mesh;
using chipcae::Real;
int failures = 0;

void require(bool ok, std::string_view message) {
    if (!ok)
        throw std::runtime_error(std::string(message));
}
template <class F>
void test(std::string_view name, F body) {
    try {
        body();
    } catch (const std::exception& e) {
        ++failures;
        std::cerr << "FAIL " << name << ": " << e.what() << '\n';
    }
}
template <class T>
T value(Expected<T> result) {
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}
template <class T>
void error(const Expected<T>& result, std::string_view path, std::string_view reason) {
    require(!result, "expected rejection, got success");
    require(result.error().path == path,
            "wrong error path: " + result.error().path + ": " + result.error().reason);
    require(result.error().reason == reason,
            "expected reason: " + std::string(reason) +
                "\nactual reason: " + result.error().reason);
}
StackModel stack(std::initializer_list<Local> counts) {
    StackModel s;
    s.outline.box = {0, 0, 1, 1};
    for (auto n : counts) {
        Layer l;
        l.name = "layer-" + std::to_string(s.layers.size());
        l.material = "solid";
        l.kind = "Explicit";
        l.thickness = Real(n);
        l.n_elem_min = n;
        s.layers.push_back(l);
    }
    return s;
}
GridOptions options(Local floor = 4) {
    GridOptions o;
    o.levels = 1;
    o.kz_min = floor;
    return o;
}
std::vector<Local> counts(const StackModel& s) {
    std::vector<Local> result;
    for (const auto& l : s.layers)
        result.push_back(l.n_elem_min);
    return result;
}
// Every entry path must reject the same first violation without modifying its input.
void rejected(const StackModel& s,
              const GridOptions& o,
              std::string_view path,
              std::string_view reason,
              bool candidates = true) {
    const auto before = counts(s);
    std::string problems;
    auto check = [&](std::string_view entry, const auto& result) {
        try {
            error(result, path, reason);
        } catch (const std::exception& e) {
            problems += std::string(entry) + ": " + e.what() + '\n';
        }
    };
    check("builder", build_tensor_grid(s, o));
    check("polyset builder", build_tensor_grid(s, o, Polyset{}));
    if (candidates)
        check("candidates", hierarchy_candidates(s, o));
    require(counts(s) == before, "rejection changed input layer counts");
    require(problems.empty(), problems);
}
bool bits(Real a, Real b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}
void same(const std::vector<Real>& a, const std::vector<Real>& b) {
    require(a.size() == b.size(), "floating vector size changed");
    for (std::size_t i = 0; i < a.size(); ++i)
        require(bits(a[i], b[i]), "floating field changed bits");
}
void same(const HexMeshArrays& a, const HexMeshArrays& b) {
    for (int axis = 0; axis < 3; ++axis)
        same(a.axes[axis], b.axes[axis]);
    same(a.vertices, b.vertices);
    same(a.attr_frame, b.attr_frame);
    same(a.nodes, b.nodes);
    same(a.copper_phi, b.copper_phi);
    require(a.hex == b.hex && a.attribute == b.attribute && a.bdr_quad == b.bdr_quad &&
                a.bdr_attribute == b.bdr_attribute && a.elem_gid == b.elem_gid &&
                a.node_gid == b.node_gid && a.node_layer == b.node_layer &&
                a.partitioning == b.partitioning && a.node_column == b.node_column &&
                a.copper_layer_of_layer == b.copper_layer_of_layer &&
                a.internal_interfaces == b.internal_interfaces && a.order == b.order &&
                a.pending_cut == b.pending_cut && a.face_sets == b.face_sets,
            "integer or string mesh field changed");
    require(a.attr_table.layers == b.attr_table.layers &&
                a.attr_table.references == b.attr_table.references &&
                a.attr_table.materials == b.attr_table.materials &&
                a.attr_table.bodies == b.attr_table.bodies &&
                a.attr_table.boundary_names == b.attr_table.boundary_names &&
                a.attr_table.entries.size() == b.attr_table.entries.size(),
            "attribute table changed");
    for (std::size_t i = 0; i < a.attr_table.entries.size(); ++i) {
        const auto& x = a.attr_table.entries[i];
        const auto& y = b.attr_table.entries[i];
        require(x.layer == y.layer && x.region == y.region && x.material == y.material &&
                    x.body == y.body,
                "attribute entry changed");
    }
    require(a.snapped.size() == b.snapped.size(), "snap report changed size");
    for (std::size_t i = 0; i < a.snapped.size(); ++i) {
        const auto& x = a.snapped[i];
        const auto& y = b.snapped[i];
        require(x.axis == y.axis && bits(x.from, y.from) && bits(x.to, y.to) &&
                    bits(x.displacement, y.displacement),
                "snap report changed");
    }
    require(a.preparation_report.size() == b.preparation_report.size(), "preparation size changed");
    for (std::size_t i = 0; i < a.preparation_report.size(); ++i) {
        const auto& x = a.preparation_report[i];
        const auto& y = b.preparation_report[i];
        require(x.name == y.name && x.side_a_bodies == y.side_a_bodies &&
                    x.side_b_bodies == y.side_b_bodies && x.aligned_faces == y.aligned_faces &&
                    x.cut_faces == y.cut_faces && bits(x.aligned_area, y.aligned_area) &&
                    bits(x.cut_area, y.cut_area),
                "preparation report changed");
    }
    const auto& x = a.grid_report;
    const auto& y = b.grid_report;
    require(x.levels == y.levels && x.rule == y.rule && x.N_L == y.N_L &&
                x.auto_selected == y.auto_selected && x.padding == y.padding &&
                x.column_ranks == y.column_ranks && x.warnings == y.warnings &&
                x.void_cells == y.void_cells && bits(x.partition_imbalance, y.partition_imbalance),
            "grid report changed");
    same(x.max_aspect_ratio, y.max_aspect_ratio);
    require(x.level_axes.size() == y.level_axes.size(), "report level count changed");
    for (std::size_t l = 0; l < x.level_axes.size(); ++l)
        for (int axis = 0; axis < 2; ++axis)
            same(x.level_axes[l][axis], y.level_axes[l][axis]);
    require(x.copper_area_m2.size() == y.copper_area_m2.size(), "copper report size changed");
    for (const auto& [name, area] : x.copper_area_m2) {
        const auto& other = y.copper_area_m2.at(name);
        require(bits(area.polygons, other.polygons) && bits(area.raster, other.raster),
                "copper report changed");
    }
}
void same_candidates(const StackModel& s, GridOptions a, GridOptions b) {
    const auto x = value(hierarchy_candidates(s, a));
    const auto y = value(hierarchy_candidates(s, b));
    require(x.size() == y.size(), "candidate row count changed");
    for (std::size_t i = 0; i < x.size(); ++i)
        require(x[i].L == y[i].L && x[i].nx0 == y[i].nx0 && x[i].ny0 == y[i].ny0 &&
                    x[i].padded_cells == y[i].padded_cells && x[i].feasible == y[i].feasible,
                "candidate row changed");
}
StackModel board(Local n) {
    auto s = stack({});
    s.outline.box = {0, 0, .056, .044};
    for (int i = 0; i < 15; ++i) {
        auto l = stack({n}).layers.front();
        l.name = (i % 2 == 0 ? "Cu-" : "BT-") + std::to_string(i);
        l.thickness = i % 2 == 0 ? 35e-6 : 74.286e-6;
        s.layers.push_back(l);
    }
    return s;
}
StackModel fcbga() {
    auto s = stack({2, 2, 2});
    s.id = "fcbga_demo";
    s.symmetry = "none";
    s.package_type = "FCBGA";
    s.outline.box = {0, 0, .02, .02};
    const std::array<std::string, 3> names{"substrate", "bump_eq", "die_layer"};
    const std::array<std::string, 3> materials{"organic_eq", "sac305_ball_eq", "underfill"};
    const std::array<Real, 3> thickness{.001, .0001, .0005};
    for (std::size_t i = 0; i < 3; ++i) {
        s.layers[i].name = names[i];
        s.layers[i].material = materials[i];
        s.layers[i].kind = i == 2 ? "Explicit" : "Homogenized";
        s.layers[i].thickness = thickness[i];
    }
    s.layers[2].regions.push_back({"die", "silicon", "", {{.005, .005, .015, .015}, {}}});
    s.activation_groups["assembly"] = {"layer:substrate", "body:die"};
    return s;
}
} // namespace

int main() {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    const auto start = std::chrono::steady_clock::now();
    test("first violation and no automatic raising", [] {
        rejected(stack({4, 2, 1}), options(), "layers/kz_min", "KZ_BELOW_MIN layer=1 kz=2 min=4");
    });
    test("option validation precedes symmetry", [] {
        auto s = stack({1});
        s.symmetry = "quarter";
        auto o = options(0);
        rejected(s, o, "grid", "invalid options");
        o.kz_min = -1;
        rejected(s, o, "grid", "invalid options");
    });
    test("zero floor alone", [] { rejected(stack({4}), options(0), "grid", "invalid options"); });
    test("legacy invalid options also precede symmetry", [] {
        auto s = stack({1});
        s.symmetry = "quarter";
        auto o = options(1);
        o.nx = 0;
        rejected(s, o, "grid", "invalid options");
    });
    test("symmetry precedes floor", [] {
        auto s = stack({1});
        s.symmetry = "quarter";
        rejected(s, options(), "symmetry", "symmetry other than none is not implemented");
    });
    test("outline and names precede floor", [] {
        rejected(stack({}), options(), "outline", "positive box and nonempty layers required");
        auto s = stack({1, 1});
        s.layers[1].name = s.layers[0].name;
        rejected(s, options(), "layers", "duplicate layer or region name");
        s = stack({1});
        s.layers[0].regions.push_back({s.layers[0].name, "solid", "", {{0, 0, 1, 1}, {}}});
        rejected(s, options(), "regions", "ambiguous cross-layer region name");
    });
    test("floor precedes budgets and thickness", [] {
        auto s = stack({4, 2, 1});
        s.layers[0].thickness = -1;
        auto o = options();
        o.cell_budget = 1;
        rejected(s, o, "layers/kz_min", "KZ_BELOW_MIN layer=1 kz=2 min=4");
    });
    test("default and explicit one preserve FCBGA baseline bits", [] {
        GridOptions a;
        a.max_ratio = 10; // The fixture has a 10:1 interface jump.
        auto b = a;
        b.kz_min = 1;
        const auto x = value(build_tensor_grid(fcbga(), a));
        same(x, value(build_tensor_grid(fcbga(), b)));
        same(x, value(build_tensor_grid(fcbga(), b, Polyset{})));
        same_candidates(fcbga(), a, b);
        // plan_axes' nearest-integer rounding gives 4x4x6 (was 5x5x6: the last
        // [0.015, 0.02] quotient 1.0000000000000002 is roundoff, not a second cell).
        // Derived from an independent model of the 4x4x6 grid and mesh_digest bytes;
        // the same model reproduces the former 5x5x6 baseline af8fe808...
        require(chipcae::preview::detail::digest(x).sha256 ==
                    "32f69539c4bc346b066329cd42ca67849a0c541513f4e12694465c1815b9bd93",
                "FCBGA digest drift");
    });
    test("compliant grading preserves every field and exact layer tops", [] {
        auto s = stack({4, 4, 6});
        s.layers[1].grading = 1.5;
        auto a = options(1);
        a.max_ratio = 10;
        a.nx = 4;
        a.ny = 3;
        a.ranks = 2;
        auto b = a;
        b.kz_min = 4;
        const auto before = counts(s);
        auto x = value(build_tensor_grid(s, b));
        require(x.axes[2].size() == 15, "nz must be exactly 14");
        Real top = 0;
        std::size_t k = 0;
        for (const auto& l : s.layers) {
            top += l.thickness;
            k += static_cast<std::size_t>(l.n_elem_min);
            require(bits(x.axes[2][k], top), "layer top differs from cumulative thickness bits");
        }
        same(x, value(build_tensor_grid(s, a)));
        same(x, value(build_tensor_grid(s, b, Polyset{})));
        same_candidates(s, a, b);
        require(counts(s) == before, "successful call changed input counts");
        require(value(layer_divisions(s, x)) == std::vector<Local>({4, 4, 6}),
                "wrong actual counts");
    });
    for (const auto& void_layers :
         std::vector<std::vector<std::size_t>>{{0}, {1}, {2}, {0, 1}, {1, 2}, {0, 1, 2}}) {
        for (bool partial : {false, true}) {
            test("void layer counts after node pruning", [&] {
                auto s = stack({2, 3, 4});
                s.layers[1].grading = 1.25;
                for (auto li : void_layers) {
                    s.layers[li].material.clear();
                    if (partial)
                        s.layers[li].regions.push_back(
                            {"island-" + std::to_string(li), "solid", "", {{0, 0, .5, .5}, {}}});
                }
                auto o = options(1);
                o.nx = o.ny = 2;
                o.max_ratio = 10;
                const auto legacy = value(build_tensor_grid(s, o));
                require(legacy.grid_report.void_cells > 0, "fixture did not remove void cells");
                require(legacy.node_layer.size() <
                            legacy.axes[0].size() * legacy.axes[1].size() * legacy.axes[2].size(),
                        "fixture did not prune nodes");
                o.kz_min = 2;
                same(legacy, value(build_tensor_grid(s, o)));
                same(legacy, value(build_tensor_grid(s, o, Polyset{})));
                require(value(layer_divisions(s, legacy)) == std::vector<Local>({2, 3, 4}),
                        "report-only counts changed after pruning");
                if (!legacy.node_layer.empty()) {
                    auto bad = legacy;
                    bad.node_layer.back() = -1;
                    error(layer_divisions(s, bad),
                          "layers/kz_min",
                          "layer divisions do not match stack layers");
                    bad = legacy;
                    bad.node_gid.pop_back();
                    error(layer_divisions(s, bad),
                          "layers/kz_min",
                          "layer divisions do not match stack layers");
                }
                for (auto& layer : s.layers)
                    layer.n_elem_min = 99;
                require(value(layer_divisions(s, legacy)) == std::vector<Local>({2, 3, 4}),
                        "pruned counts echoed requested minima");
            });
        }
    }
    struct BudgetCase {
        const char* name;
        Local nx, ny;
        chipcae::Index budget;
        const char* original;
        const char* suffix;
    };
    for (const auto& c :
         {BudgetCase{"xy budget",
                     2,
                     3,
                     5,
                     "requested xy resolution exceeds budget; reduce nx/ny explicitly",
                     " [kz_min=4 nz=4 nx=2 ny=3 dense_cells=24 cell_budget=5]"},
          BudgetCase{"z budget",
                     1,
                     1,
                     3,
                     "minimum layer counts exceed budget; revise n_elem_min explicitly",
                     " [kz_min=4 nz=4 nx=1 ny=1 dense_cells=4 cell_budget=3]"},
          BudgetCase{"xyz budget",
                     2,
                     3,
                     23,
                     "requested xyz resolution exceeds budget; revise nx/ny/n_elem_min explicitly",
                     " [kz_min=4 nz=4 nx=2 ny=3 dense_cells=24 cell_budget=23]"}}) {
        test(c.name, [&] {
            auto o = options();
            o.nx = c.nx;
            o.ny = c.ny;
            o.cell_budget = c.budget;
            rejected(stack({4}), o, "cell_budget", std::string(c.original) + c.suffix);
        });
        test(std::string(c.name) + " legacy reason", [&] {
            auto o = options(1);
            o.nx = c.nx;
            o.ny = c.ny;
            o.cell_budget = c.budget;
            rejected(stack({4}), o, "cell_budget", c.original);
        });
    }
    for (int axis : {0, 1}) {
        for (Local floor : {1, 4}) {
            test("refinement axis=" + std::to_string(axis) + " floor=" + std::to_string(floor),
                 [&] {
                     auto s = stack({4});
                     Inclusion feature{"feature", "solid", "", {{0, 0, 1, 1}, {}}};
                     feature.footprint.box[axis + 2] = .001;
                     s.layers[0].regions.push_back(feature);
                     auto o = options(floor);
                     o.nx = 2;
                     o.ny = 3;
                     o.cell_budget = 1000;
                     std::string reason = "xy grading refinement exceeds budget; revise feature "
                                          "spacing or nx/ny explicitly";
                     if (floor > 1)
                         reason += " [kz_min=4 nz=4 nx=2 ny=3 dense_cells=24 cell_budget=1000]";
                     rejected(s, o, "cell_budget", reason);
                 });
        }
    }
    for (Local floor : {1, 2}) {
        test("padding floor=" + std::to_string(floor), [&] {
            auto o = options(floor);
            o.nx = o.ny = 17;
            o.levels = 2;
            o.ranks = 3;
            o.cell_budget = 600;
            std::string reason = "hierarchy padding violates budget or max_ratio";
            if (floor > 1)
                reason += " [kz_min=2 nz=2 nx=18 ny=18 dense_cells=648 cell_budget=600]";
            rejected(stack({2}), o, "HIERARCHY_INVALID", reason, false);
            require(!value(hierarchy_candidates(stack({2}), o))[1].feasible,
                    "padding candidate feasible");
        });
    }
    test("display multiplication overflow", [] {
        auto o = options();
        o.nx = o.ny = std::numeric_limits<Local>::max();
        o.cell_budget = 1;
        rejected(stack({4, 4}),
                 o,
                 "cell_budget",
                 "requested xy resolution exceeds budget; reduce nx/ny explicitly"
                 " [kz_min=4 nz=8 nx=2147483647 ny=2147483647 dense_cells=overflow cell_budget=1]");
    });
    test("early z rejection still displays the complete layer sum", [] {
        auto o = options();
        o.cell_budget = 7;
        rejected(stack({4, 4, 6}),
                 o,
                 "cell_budget",
                 "minimum layer counts exceed budget; revise n_elem_min explicitly"
                 " [kz_min=4 nz=14 nx=1 ny=1 dense_cells=14 cell_budget=7]");
    });
    test("complete layer sum legacy reason", [] {
        auto o = options(1);
        o.cell_budget = 7;
        rejected(stack({4, 4, 6}),
                 o,
                 "cell_budget",
                 "minimum layer counts exceed budget; revise n_elem_min explicitly");
    });
    test("display sum is wider than Local", [] {
        const auto n = std::numeric_limits<Local>::max();
        auto o = options();
        o.cell_budget = 1;
        rejected(stack({n, n, n, n, n}),
                 o,
                 "cell_budget",
                 "minimum layer counts exceed budget; revise n_elem_min explicitly"
                 " [kz_min=4 nz=10737418235 nx=1 ny=1 dense_cells=10737418235 cell_budget=1]");
    });
    for (Local floor : {1, 4}) {
        test("interface operands floor=" + std::to_string(floor), [&] {
            auto s = stack({4, 4});
            s.layers[0].name = "Cu";
            s.layers[1].name = "BT";
            s.layers[0].thickness = 35e-6;
            s.layers[1].thickness = 74.286e-6;
            std::string reason =
                "interface adjacent size ratio exceeds max_ratio; refine layer counts";
            if (floor > 1)
                reason += " [kz_min=4 lower=Cu upper=BT dz_lower=8.7499999999999992e-06 "
                          "dz_upper=1.85715e-05 ratio=2.1224571428571428 max_ratio=2]";
            rejected(s, options(floor), "layers", reason);
        });
    }
    test("graded interface reports last lower cell rather than average thickness", [] {
        auto s = stack({4, 4});
        s.layers[0].grading = 2;
        s.layers[0].thickness = 15;
        s.layers[1].thickness = 1;
        rejected(s,
                 options(),
                 "layers",
                 "interface adjacent size ratio exceeds max_ratio; refine layer counts"
                 " [kz_min=4 lower=layer-0 upper=layer-1 dz_lower=8 dz_upper=0.25 ratio=32 "
                 "max_ratio=2]");
    });
    test("first-layer roundoff ratio failure has valid layer names", [] {
        auto s = stack({4});
        s.layers[0].grading = 1.1;
        s.layers[0].thickness = 1;
        auto o = options();
        o.max_ratio = 1.1;
        rejected(s,
                 o,
                 "layers",
                 "interface adjacent size ratio exceeds max_ratio; refine layer counts"
                 " [kz_min=4 lower=layer-0 upper=layer-0 dz_lower=0.26071967248437833 "
                 "dz_upper=0.28679163973281624 ratio=1.1000000000000003 "
                 "max_ratio=1.1000000000000001]");
        o.kz_min = 1;
        rejected(
            s, o, "layers", "interface adjacent size ratio exceeds max_ratio; refine layer counts");
    });
    const std::array<std::string, 3> board_interface_suffix{
        " [kz_min=4 lower=Cu-0 upper=BT-1 dz_lower=8.7499999999999992e-06 dz_upper=1.85715e-05 "
        "ratio=2.1224571428571428 max_ratio=2]",
        " [kz_min=4 lower=Cu-0 upper=BT-1 dz_lower=4.3749999999999996e-06 dz_upper=9.28575e-06 "
        "ratio=2.1224571428571428 max_ratio=2]",
        " [kz_min=4 lower=Cu-0 upper=BT-1 dz_lower=2.1874999999999998e-06 dz_upper=4.642875e-06 "
        "ratio=2.1224571428571428 max_ratio=2]"};
    std::size_t interface_case = 0;
    for (Local n : {4, 8, 16}) {
        test("doubling preserves reported interface ratio kz=" + std::to_string(n), [&] {
            rejected(board(n),
                     options(),
                     "layers",
                     "interface adjacent size ratio exceeds max_ratio; refine layer counts" +
                         board_interface_suffix[interface_case]);
        });
        ++interface_case;
    }
    test("layer counts derive from nodes, not requested minimum", [] {
        auto s = stack({99, 99, 99});
        HexMeshArrays m;
        m.axes[2] = {0, 1, 2, 3, 4, 5, 6};
        m.node_layer = {0, 0, 0, 1, 2, 2, 2, 0, 0, 0, 1, 2, 2, 2};
        require(value(layer_divisions(s, m)) == std::vector<Local>({2, 1, 3}),
                "echoed input counts");
    });
    test("only cell-side node IDs determine counts", [] {
        const auto s = stack({99, 99, 99});
        HexMeshArrays m;
        m.axes[2] = {0, 1, 2, 3};
        m.node_layer = {2, 0, 1, 2, 2, 0, 1, 2};
        require(value(layer_divisions(s, m)) == std::vector<Local>({1, 1, 1}),
                "count included the unused bottom node");
    });
    using Mutation = std::function<void(StackModel&, HexMeshArrays&)>;
    const std::vector<std::pair<std::string, Mutation>> malformed{
        {"empty stack", [](auto& s, auto&) { s.layers.clear(); }},
        {"empty z axis", [](auto&, auto& m) { m.axes[2].clear(); }},
        {"no z cell", [](auto&, auto& m) { m.axes[2] = {0}; }},
        {"no blocks", [](auto&, auto& m) { m.node_layer.clear(); }},
        {"short first block", [](auto&, auto& m) { m.node_layer.resize(3); }},
        {"truncated final block", [](auto&, auto& m) { m.node_layer.pop_back(); }},
        {"blocks disagree", [](auto&, auto& m) { m.node_layer.back() = 0; }},
        {"negative ID", [](auto&, auto& m) { m.node_layer[0] = m.node_layer[5] = -1; }},
        {"out of range ID", [](auto&, auto& m) { m.node_layer[1] = m.node_layer[6] = 3; }},
        {"middle block disagrees",
         [](auto&, auto& m) {
             m.node_layer.insert(m.node_layer.end(), {0, 0, 1, 2, 2});
             m.node_layer[6] = 1;
         }},
        {"decreasing", [](auto&, auto& m) { m.node_layer = {0, 0, 1, 0, 2, 0, 0, 1, 0, 2}; }},
        {"missing layer", [](auto&, auto& m) { m.node_layer = {0, 0, 0, 2, 2, 0, 0, 0, 2, 2}; }},
        {"block zero disagrees", [](auto&, auto& m) { m.node_layer[5] = 1; }}};
    for (const auto& [name, mutate] : malformed)
        test(name, [&] {
            auto s = stack({1, 1, 2});
            HexMeshArrays m;
            m.axes[2] = {0, 1, 2, 3, 4};
            m.node_layer = {0, 0, 1, 2, 2, 0, 0, 1, 2, 2};
            mutate(s, m);
            error(layer_divisions(s, m),
                  "layers/kz_min",
                  "layer divisions do not match stack layers");
        });
    test("one layer counts", [] {
        const auto s = stack({4});
        const auto m = value(build_tensor_grid(s, options()));
        require(value(layer_divisions(s, m)) == std::vector<Local>({4}),
                "one-layer count incorrect");
    });
    test("synthetic board rejects one without raising",
         [] { rejected(board(1), options(), "layers/kz_min", "KZ_BELOW_MIN layer=0 kz=1 min=4"); });
    for (chipcae::Index budget : {50000, 200000}) {
        test("synthetic board budget=" + std::to_string(budget), [&] {
            auto o = options();
            o.nx = 56;
            o.ny = 44;
            o.levels = 0;
            o.max_ratio = 100;
            o.cell_budget = budget;
            const auto s = board(4);
            if (budget == 50000) {
                rejected(
                    s,
                    o,
                    "cell_budget",
                    "requested xyz resolution exceeds budget; revise nx/ny/n_elem_min explicitly"
                    " [kz_min=4 nz=60 nx=56 ny=44 dense_cells=147840 cell_budget=50000]");
            } else {
                const auto m = value(build_tensor_grid(s, o));
                require(m.axes[2].size() == 61, "board nz must be 60");
                require(value(layer_divisions(s, m)) == std::vector<Local>(15, 4),
                        "board floor lost");
                require(counts(s) == std::vector<Local>(15, 4), "board counts changed");
            }
        });
    }
    test("fixed hierarchy has proportional cells and unchanged interface ratios", [] {
        auto o = options();
        o.nx = 56;
        o.ny = 44;
        o.levels = 4;
        o.max_ratio = 100;
        o.cell_budget = 800000;
        const auto middle = value(build_tensor_grid(board(8), o));
        const auto B = static_cast<chipcae::Index>((middle.elem_gid.size() + 999) / 1000 * 1000);
        std::size_t first_cells = 0;
        std::uint64_t first_ratio = 0;
        for (Local n : {4, 8, 16}) {
            o.cell_budget = B * n / 8;
            const auto s = board(n);
            const auto m = value(build_tensor_grid(s, o));
            same(m.axes[0], middle.axes[0]);
            same(m.axes[1], middle.axes[1]);
            require(m.grid_report.levels == 4, "hierarchy changed");
            if (n == 4)
                first_cells = m.elem_gid.size();
            require(m.elem_gid.size() == first_cells * static_cast<std::size_t>(n / 4),
                    "cell ratio not 1:2:4");
            // Uniform grading: these are exactly plan_z's comparison operands.
            const Real lower = s.layers[0].thickness / n;
            const Real upper = s.layers[1].thickness / n;
            const auto ratio = std::bit_cast<std::uint64_t>(std::max(lower / upper, upper / lower));
            if (n == 4)
                first_ratio = ratio;
            require(ratio == first_ratio, "interface ratio changed under uniform doubling");
            test("fixed hierarchy layer_divisions kz=" + std::to_string(n), [&] {
                require(value(layer_divisions(s, m)) == std::vector<Local>(15, n), "floor changed");
            });
        }
        o.cell_budget = static_cast<chipcae::Index>(middle.elem_gid.size()) - 1;
        const auto bad = build_tensor_grid(board(8), o);
        require(!bad, "insufficient budget silently lowered counts");
        require(bad.error().path == "cell_budget" || bad.error().path == "HIERARCHY_INVALID",
                "wrong budget path");
    });
    const auto elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << "MEASURE layer_min_cells wall_s=" << elapsed << " failures=" << failures << '\n';
    if (elapsed > 20) {
        ++failures;
        std::cerr << "FAIL layer_min_cells exceeds 20 seconds\n";
    }
    return failures ? 1 : 0;
}
