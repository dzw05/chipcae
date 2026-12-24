#include "checks.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <map>
#include <set>

namespace acceptance {
void capacity_tests(Suite&);
void validation_tests(Suite&);

// Lookup from the handoff table only. No production coordinate arithmetic in the oracle.
std::optional<Id> expected_id(Cell target) {
    for (const auto& row : fixture::rows)
        if (row.cell == target)
            return row.id;
    return std::nullopt;
}

template <class Lookup>
int mismatches(Lookup lookup) {
    int errors = 0;
    for (const auto& row : fixture::rows)
        errors += lookup(row) != row.id;
    return errors;
}

void indexing(Suite& suite) {
    constexpr auto shape = fixture::index_shape;
    suite.run("transpose_control", 24, [](Check& check) {
        check(fixture::index_shape == Shape{2, 3, 4} && std::size(fixture::rows) == 24,
              "wrong handoff dimensions");
        std::set<Cell> seen;
        for (const auto& row : fixture::rows) {
            check(seen.insert(row.cell).second, "duplicate handoff coordinate");
            const auto [i, j, k] = row.cell;
            check(i >= 0 && i < 2 && j >= 0 && j < 3 && k >= 0 && k < 4, "handoff coordinate");
            check(row.prototype == (i * 3 + j) * 4 + k, "prototype injection");
        }
        check(mismatches([](auto row) { return row.id; }) == 0, "valid control failed");
        check(mismatches([](auto row) { return row.prototype; }) == 16,
              "transposed i/j order escaped independent check");
    });
    suite.run("cell_order", 24, [=](Check& check) {
        int wrong = mismatches([=](auto row) { return cell_id(shape, row.cell); });
        check(wrong == 0, "wrong or missing cell_id for " + std::to_string(wrong) + "/24 rows");
        check(cell_id(shape, {1, 0, 0}) == 4 && cell_id(shape, {0, 1, 0}) == 8 &&
                  cell_id(shape, {1, 2, 3}) == 23,
              "non-square index anchors");
        check(!cell_id(shape, {2, 0, 0}) && !cell_id(shape, {0, -1, 0}) &&
                  !cell_id(shape, {0, 0, 4}),
              "out-of-bounds coordinate");
    });
    suite.run("inverse_dof", 24, [=](Check& check) {
        int wrong = 0;
        for (const auto& [cell, id, prototype] : fixture::rows) {
            const auto xyz = coordinates(shape, id);
            const auto dof = cv_dof(shape, id);
            const auto cv = dof_cv(shape, id);
            wrong += xyz != cell || dof != id || cv != id || cell_id(shape, *xyz) != id;
        }
        check(!wrong,
              "coordinate inverse or identity CV/DOF missing for " + std::to_string(wrong) +
                  "/24 rows");
        check(!coordinates(shape, 24) && !coordinates(shape, -1) && !cv_dof(shape, 24) &&
                  !dof_cv(shape, -1),
              "out-of-bounds id");
    });
    suite.run("neighbours", 24, [=](Check& check) {
        int wrong = 0;
        for (const auto& row : fixture::rows)
            for (std::size_t axis = 0; axis < 3; ++axis)
                for (int step : {-1, 1}) {
                    auto target = row.cell;
                    target[axis] += step;
                    wrong += neighbour(shape, row.id, axis, step) != expected_id(target);
                }
        check(!wrong, "wrong implicit neighbour count " + std::to_string(wrong));
    });
    suite.run("invalid_topology", 24, [=](Check& check) {
        check(!neighbour(shape, 0, 3, 1) && !neighbour(shape, 0, 1, 0) &&
                  !neighbour(shape, 0, 1, 2) && !neighbour(shape, -1, 0, 1),
              "invalid neighbour request");
        for (Shape bad : {Shape{0, 1, 1}, Shape{1ULL << 63, 2, 1}, Shape{1, 1, 1000001}})
            check(!cell_id(bad, {0, 0, 0}) && !coordinates(bad, 0) && !cv_dof(bad, 0) &&
                      !dof_cv(bad, 0),
                  "invalid topology accepted");
    });
}

void axes(Suite& suite) {
    suite.run("mandatory_axes", 24, [](Check& check) {
        auto p = success(check, plan_mesh(coverage_input(), coverage_seed(), {}));
        check(p.shape == Shape{4, 3, 2}, "dimensions after insertion");
        check_axis(check, p.axes.x_m, {0, um(80), um(160), um(240), um(320)});
        check_axis(check, p.axes.y_m, {0, um(80), um(160), um(240)});
        check_axis(check, p.axes.z_m, {0, um(40), um(80)});
    });
    suite.run("physical_layer_order", 24, [](Check& check) {
        auto input = coverage_input();
        std::reverse(input.layers.begin(), input.layers.end());
        auto p = success(check, plan_mesh(input, coverage_seed(), {}));
        check(p.block_source_id == std::vector<Id>{-1, -1, 0, 2, 10, 0}, "layers reordered by id");
        check(p.block_bounds.at(0) == Bounds{0, 2, 0, 2, 0, 1} &&
                  p.block_bounds.at(3) == Bounds{0, 2, 0, 1, 1, 2},
              "wrong z intervals after reversing stack");
    });
    suite.run("nonuniform_f8", 60, [](Check& check) {
        auto input = coverage_input();
        // Distinct block and die planes. Seed includes one exact duplicate
        // of a required plane and one representable step beyond another.
        input.blocks[0].rect_um[2] = 120;
        const auto adjacent = std::nextafter(um(160), um(320));
        AxisSeed seed{
            {0, um(120), adjacent, um(307), um(320)}, {0, um(5), um(240)}, {0, um(10), um(80)}};
        auto p = success(check, plan_mesh(input, seed, {}));
        check(p.shape == Shape{5, 4, 3}, "nonuniform dimensions");
        check_axis(check, p.axes.x_m, {0, um(120), um(160), adjacent, um(307), um(320)});
        check_axis(check, p.axes.y_m, {0, um(5), um(80), um(160), um(240)});
        check_axis(check, p.axes.z_m, {0, um(10), um(40), um(80)});
        for (const auto* axis : {&p.axes.x_m, &p.axes.y_m, &p.axes.z_m})
            for (double value : *axis) {
                char text[64];
                auto [end, encoded] = std::to_chars(text, text + sizeof text, value);
                check(encoded == std::errc{}, "f8 encode");
                double restored{};
                auto [next, decoded] = std::from_chars(text, end, restored);
                check(decoded == std::errc{} && next == end && exact(value, restored),
                      "f8 serialization changed bits");
            }
        check(std::ranges::find(p.block_bounds, Bounds{0, 1, 0, 2, 0, 2}) != p.block_bounds.end(),
              "source must span all subdivisions of the layer");
    });
    suite.run("spot_edges", 24, [](Check& check) {
        auto input = coverage_input();
        auto with = plan_mesh(input, coverage_seed(), {});
        input.dies[0].spots.clear();
        auto without = plan_mesh(input, coverage_seed(), {});
        auto a = success(check, std::move(with));
        auto b = success(check, std::move(without));
        check_axis(check, a.axes.x_m, b.axes.x_m);
        check_axis(check, a.axes.y_m, b.axes.y_m);
        check_axis(check, a.axes.z_m, b.axes.z_m);
        check(a.shape == Shape{4, 3, 2} && a.block_bounds == b.block_bounds,
              "spot edges changed mesh");
    });
}

// Half-open ranges and cell ownership hand-tabulated in audit order. Each
// pair in the cell table is the bottom and top block at one XY position.
constexpr std::array<Bounds, 6> bounds{{{0, 2, 0, 1, 0, 1},
                                        {2, 4, 0, 1, 0, 1},
                                        {0, 4, 1, 3, 0, 1},
                                        {0, 2, 0, 2, 1, 2},
                                        {2, 4, 0, 2, 1, 2},
                                        {0, 4, 2, 3, 1, 2}}};
constexpr std::array<Id, 24> owners{0, 3, 0, 3, 1, 4, 1, 4, 2, 3, 2, 3,
                                    2, 4, 2, 4, 2, 5, 2, 5, 2, 5, 2, 5};
struct Association {
    Id source;
    std::string_view layer, material, die;
    Id tensor;
};
constexpr std::array<Association, 6> associations{{{2, "L1", "M2", "", 1},
                                                   {10, "L1", "M2", "", 1},
                                                   {0, "L1", "M1", "", 0},
                                                   {-1, "L2", "M3", "D1", 2},
                                                   {-1, "L2", "M3", "D2", 2},
                                                   {0, "L2", "M2", "", 1}}};

bool unique_cover(std::span<const Bounds> boxes) {
    std::size_t row = 0;
    for (Id j = 0; j < 3; ++j)
        for (Id i = 0; i < 4; ++i)
            for (Id k = 0; k < 2; ++k) {
                int hits = 0;
                Id owner = -1;
                for (std::size_t b = 0; b < boxes.size(); ++b) {
                    auto [x0, x1, y0, y1, z0, z1] = boxes[b];
                    if (x0 <= i && i < x1 && y0 <= j && j < y1 && z0 <= k && k < z1) {
                        ++hits;
                        owner = static_cast<Id>(b);
                    }
                }
                if (hits != 1 || owner != owners[row++])
                    return false;
            }
    return row == owners.size();
}

// Reconstruct input supports from the actual source and region columns.
// The independent reference uses the fixture's integer 80 um pitch.
void reconstruct(Check& check, const MeshInput& input, const MeshPlan& p) {
    using Key = std::pair<Id, std::string>;
    std::map<Key, std::set<Cell>> wanted, got;
    auto add_rect = [&](Key key, const std::string& layer, const Rect& rect) {
        for (Id j = 0; j < 3; ++j)
            for (Id i = 0; i < 4; ++i)
                if (rect[0] <= 80 * i && 80 * (i + 1) <= rect[2] && rect[1] <= 80 * j &&
                    80 * (j + 1) <= rect[3])
                    wanted[key].insert({i, j, layer == "L1" ? 0 : 1});
    };
    for (const auto& b : input.blocks)
        add_rect({std::get<Id>(b.id), ""}, b.layer_id, b.rect_um);
    for (const auto& d : input.dies)
        add_rect({-1, d.id}, d.layer_id, d.rect_um);
    for (std::size_t b = 0; b < p.block_id.size(); ++b) {
        const Id source = p.block_source_id[b];
        if (source == 0)
            continue;
        const auto& r = p.regions.at(static_cast<std::size_t>(p.block_region[b]));
        auto& group = got[{source, r.die_id.value_or("")}];
        auto [x0, x1, y0, y1, z0, z1] = p.block_bounds[b];
        for (Id k = z0; k < z1; ++k)
            for (Id j = y0; j < y1; ++j)
                for (Id i = x0; i < x1; ++i)
                    group.insert({i, j, k});
    }
    check(wanted.size() == 4 && got == wanted,
          "source groups do not reconstruct input blocks and dies");
}

void provenance(Check& check, const MeshPlan& p) {
    check(p.regions.size() == 6 && p.tensors.size() == 3, "region or used tensor count");
    std::set<std::string> sides;
    std::set<Id> regions;
    for (std::size_t row = 0; row < p.regions.size(); ++row) {
        const auto& r = p.regions[row];
        check(row == 0 || r.id > p.regions[row - 1].id, "native region order");
        check(!r.material_side.empty() && sides.insert(r.material_side).second,
              "missing or shared material side");
    }
    for (std::size_t b = 0; b < associations.size(); ++b) {
        auto [source, layer, material, die, tensor] = associations[b];
        check(p.block_id.at(b) == static_cast<Id>(b) && p.block_source_id.at(b) == source,
              "final id or source id");
        const auto region = p.block_region.at(b);
        check(region >= 0 && regions.insert(region).second, "distinct source regions");
        const auto& r = p.regions.at(static_cast<std::size_t>(region));
        check(r.layer_id == layer && r.material_id == material &&
                  r.die_id.has_value() == !die.empty() && r.die_id.value_or("") == die,
              "block region provenance");
        check(p.block_tensor.at(b) == tensor, "block tensor association");
        const auto& t = p.tensors.at(static_cast<std::size_t>(tensor));
        constexpr double conductivity[] = {12, 8, 45};
        check(t.kind == 0 && t.material_id == material, "scalar kind and material order");
        for (double k : t.diag)
            check(exact(k, conductivity[tensor]), "scalar tensor diagonal");
    }
    std::size_t visited = 0;
    visit_cells(p, [&](const CellOwner& cell) {
        const auto b = static_cast<std::size_t>(owners.at(visited));
        check(cell.cv == static_cast<Id>(visited++) && cell.block == static_cast<Id>(b),
              "cell order or owner");
        const auto& r = p.regions.at(static_cast<std::size_t>(p.block_region[b]));
        check(cell.region == r.id && cell.material_side == r.material_side &&
                  cell.tensor == associations[b].tensor,
              "cell region, material side or tensor");
    });
    check(visited == 24, "incomplete streamed ownership");
}

void coverage(Suite& suite, const char* output) {
    suite.run("coverage_controls", 24, [](Check& check) {
        check(unique_cover(bounds), "golden table inconsistency");
        auto broken = bounds;
        broken[1][0] = 1;
        check(!unique_cover(broken), "overlap escaped checker");
        broken[1][0] = 3;
        check(!unique_cover(broken), "hole escaped checker");
        broken = bounds;
        std::swap(broken[0], broken[1]);
        check(!unique_cover(broken), "wrong owners escaped checker");
    });
    suite.run("coverage", 24, [=](Check& check) {
        auto input = coverage_input();
        auto p = success(check, plan_mesh(input, coverage_seed(), {}));
        check(p.block_id.size() == 6 && p.block_source_id.size() == 6 &&
                  p.block_region.size() == 6 && p.block_tensor.size() == 6,
              "block column lengths");
        check(unique_cover(p.block_bounds), "missing, duplicate or misplaced cell");
        check(std::ranges::equal(bounds, p.block_bounds), "sorted maximal half-open bounds");
        provenance(check, p);
        reconstruct(check, input, p);
        check(p.material_evidence == input.material_evidence, "evidence bytes or order lost");
        fixture::write_plan(p, output);
    });
    suite.run("full_replacement", 24, [](Check& check) {
        auto input = coverage_input();
        for (auto& block : input.blocks)
            block.rect_um[3] = 240;
        auto seed = coverage_seed();
        seed.y_m.insert(seed.y_m.begin() + 1, um(80));
        auto p = success(check, plan_mesh(input, seed, {}));
        check(p.regions.size() == 5 && p.tensors.size() == 2, "empty L1 background or unused M1");
        check(p.block_source_id == std::vector<Id>{2, 10, -1, -1, 0}, "replaced layer sources");
        check(p.tensors[0].material_id == "M2" && p.tensors[1].material_id == "M3",
              "used tensor order");
        for (const auto& r : p.regions)
            check(r.material_id != "M1", "orphaned background region");
    });
    suite.run("staggered_gaps", 24, [](Check& check) {
        auto input = coverage_input();
        input.blocks[0].rect_um = {80, 0, 160, 240};
        input.blocks[1].rect_um = {240, 80, 320, 160};
        input.layers[1].thickness_um = 80;
        auto p = success(check, plan_mesh(input, {}, {}));
        check(p.shape == Shape{4, 3, 2}, "mandatory planes alone");
        check_axis(check, p.axes.z_m, {0, um(40), um(120)});
        // The left gap survives an unrelated event. The right gap must
        // restart even when it returns to exactly its former x interval.
        const std::vector<Bounds> want{{0, 1, 0, 3, 0, 1},
                                       {1, 2, 0, 3, 0, 1},
                                       {2, 4, 0, 1, 0, 1},
                                       {2, 3, 1, 2, 0, 1},
                                       {3, 4, 1, 2, 0, 1},
                                       {2, 4, 2, 3, 0, 1},
                                       {0, 2, 0, 2, 1, 2},
                                       {2, 4, 0, 2, 1, 2},
                                       {0, 4, 2, 3, 1, 2}};
        check(p.block_bounds == want, "nonadjacent or nonmaximal background merge");
        check(p.block_source_id == std::vector<Id>{0, 2, 0, 0, 10, 0, -1, -1, 0},
              "staggered source order");
        check(p.block_region == std::vector<Id>{0, 1, 0, 0, 2, 0, 3, 4, 5},
              "first-use region order");
    });
}

void strip_cursor_regression(Suite& suite) {
    suite.run("strip_cursor_regression", 24, [](Check& check) {
        auto input = coverage_input();
        input.blocks[0].rect_um = {80, 0, 160, 240};
        input.blocks[1].rect_um = {240, 80, 320, 160};
        for (auto& die : input.dies) {
            die.rect_um[3] = 80;
            die.spots.clear();
        } // L2 has no foreground after strip zero; background still covers it.
        auto p = success(check, plan_mesh(input, coverage_seed(), {}));
        check(p.shape == Shape{4, 3, 2}, "regression dimensions");
        check(std::ranges::find(p.block_bounds, Bounds{0, 4, 1, 3, 1, 2}) != p.block_bounds.end(),
              "background must span strips with no foreground events");
        std::vector<Id> expected;
        for (Id j = 0; j < 3; ++j)
            for (Id i = 0; i < 4; ++i)
                for (Id k = 0; k < 2; ++k) {
                    std::vector<Id> hits;
                    for (std::size_t b = 0; b < p.block_bounds.size(); ++b) {
                        const auto& r = p.block_bounds[b];
                        if (r[0] <= i && i < r[1] && r[2] <= j && j < r[3] && r[4] <= k && k < r[5])
                            hits.push_back(p.block_id[b]);
                    }
                    check(hits.size() == 1, "independent unique coverage");
                    expected.push_back(hits.at(0));
                }
        std::size_t visited = 0;
        visit_cells(p, [&](const CellOwner& cell) {
            check(cell.cv == static_cast<Id>(visited) && cell.block == expected.at(visited),
                  "strip cursor ownership or order");
            ++visited;
        });
        check(visited == expected.size(), "strip cursor missed cells");
    });
}

void spots(Suite& suite) {
    // Unit geometry only, independent of the micrometre case constraints.
    constexpr Box cell{{0, 0, 0}, {1, 1, 1}};
    suite.run("spot_intersection", 1, [=](Check& check) {
        auto cut = intersect(cell, {{0.25, 0.125, 0}, {0.75, 0.625, 0.5}});
        check(exact(cut.volume, 0.125), "expected spot volume 1/8");
        check(exact(cut.centroid[0], 0.5) && exact(cut.centroid[1], 0.375) &&
                  exact(cut.centroid[2], 0.25),
              "expected centroid (1/2,3/8,1/4)");
    });
    suite.run("clipped_spot", 1, [=](Check& check) {
        auto cut = intersect(cell, {{0.75, 0, 0}, {1.5, 1, 0.5}});
        check(exact(cut.volume, 0.125) && exact(cut.centroid[0], 0.875), "partial cell overlap");
    });
    suite.run("touching_spot", 1, [=](Check& check) {
        check(exact(intersect(cell, {{1, 0, 0}, {2, 1, 1}}).volume, 0.),
              "face contact has zero volume");
    });
}
} // namespace acceptance

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    acceptance::Suite suite;
    indexing(suite);
    axes(suite);
    capacity_tests(suite);
    coverage(suite, argv[1]);
    validation_tests(suite);
    strip_cursor_regression(suite);
    spots(suite);
    return suite.failures ? 1 : 0;
}
