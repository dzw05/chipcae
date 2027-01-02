#include "checks.hpp"

#include <algorithm>
#include <limits>

namespace acceptance {
namespace {
constexpr auto inf = std::numeric_limits<double>::infinity();
constexpr auto nan = std::numeric_limits<double>::quiet_NaN();

void bad_input(Suite& suite,
               const std::string& name,
               auto change,
               std::string_view field,
               std::string_view object,
               std::string_view id,
               std::string_view code = "INPUT_INVALID") {
    auto input = coverage_input();
    change(input);
    suite.run(name,
              input.layers.size() + input.materials.size() + input.dies.size() +
                  input.blocks.size(),
              [&](Check& check) {
                  auto result = plan_mesh(input, coverage_seed(), {});
                  rejected(check, result, code);
                  const auto& e = std::get<Error>(result);
                  check(e.field == field, "wrong error pointer " + e.field);
                  check(e.object == object && e.id == id,
                        "wrong affected object " + e.object + "/" + e.id);
              });
}

void identities(Suite& s) {
    bad_input(
        s,
        "duplicate_die",
        [](MeshInput& x) { x.dies[1].id = "D1"; },
        "/dies/1/die_id",
        "die",
        "D1");
    bad_input(
        s,
        "duplicate_layer",
        [](MeshInput& x) { x.layers.push_back(x.layers.front()); },
        "/layers/2/layer_id",
        "layer",
        "L1");
    bad_input(
        s,
        "duplicate_material",
        [](MeshInput& x) { x.materials.push_back(x.materials[0]); },
        "/materials/3/material_id",
        "material",
        "M1");
    bad_input(
        s,
        "duplicate_spot",
        [](MeshInput& x) { x.dies[0].spots.push_back(x.dies[0].spots[0]); },
        "/dies/0/spots/1/spot_id",
        "spot",
        "S1");
    bad_input(
        s, "empty_id", [](MeshInput& x) { x.dies[1].id.clear(); }, "/dies/1/die_id", "die", "");
    bad_input(
        s,
        "duplicate_block",
        [](MeshInput& x) { x.blocks[1].id = Id{2}; },
        "/material_blocks/1/block_id",
        "block",
        "2");
    bad_input(
        s,
        "descending_blocks",
        [](MeshInput& x) { std::swap(x.blocks[0], x.blocks[1]); },
        "/material_blocks/1/block_id",
        "block",
        "2");
    auto invalid_id = [&](const char* name, BlockId value) {
        bad_input(
            s,
            name,
            [&](MeshInput& x) { x.blocks[0].id = value; },
            "/material_blocks/0/block_id",
            "block",
            "");
    };
    invalid_id("zero_id", Id{0});
    invalid_id("negative_id", Id{-1});
    invalid_id("fractional_id", 2.5);
    invalid_id("floating_id", 2.);
    invalid_id("string_id", std::string{"2"});
    invalid_id("boolean_id", true);
    bad_input(
        s,
        "unsafe_id",
        [](MeshInput& x) { x.blocks[1].id = Id{9007199254740992}; },
        "/material_blocks/1/block_id",
        "block",
        "");
    bad_input(s, "no_dies", [](MeshInput& x) { x.dies.clear(); }, "/dies", "case", "");
    bad_input(s, "no_layers", [](MeshInput& x) { x.layers.clear(); }, "/layers", "case", "");
    bad_input(
        s, "no_materials", [](MeshInput& x) { x.materials.clear(); }, "/materials", "case", "");
    bad_input(
        s,
        "layer_material",
        [](MeshInput& x) { x.layers[0].material_id = "m1"; },
        "/layers/0/material_id",
        "layer",
        "L1");
    bad_input(
        s,
        "die_layer",
        [](MeshInput& x) { x.dies[1].layer_id = "l2"; },
        "/dies/1/layer_id",
        "die",
        "D2");
    bad_input(
        s,
        "die_material",
        [](MeshInput& x) { x.dies[1].material_id = "m3"; },
        "/dies/1/material_id",
        "die",
        "D2");
    bad_input(
        s,
        "block_layer",
        [](MeshInput& x) { x.blocks[1].layer_id = "L0"; },
        "/material_blocks/1/layer_id",
        "block",
        "10");
    bad_input(
        s,
        "block_material",
        [](MeshInput& x) { x.blocks[1].material_id = "M0"; },
        "/material_blocks/1/material_id",
        "block",
        "10");
}

void geometry(Suite& s) {
    bad_input(
        s,
        "footprint_pitch",
        [](MeshInput& x) { x.footprint_um[0] = 321; },
        "/footprint_um/0",
        "case",
        "");
    bad_input(
        s,
        "die_pitch",
        [](MeshInput& x) { x.dies[1].rect_um[0] = 161; },
        "/dies/1/rect_um",
        "die",
        "D2");
    bad_input(
        s,
        "block_fraction",
        [](MeshInput& x) { x.blocks[0].rect_um[2] = 159.5; },
        "/material_blocks/0/rect_um",
        "block",
        "2");
    bad_input(
        s,
        "layer_depth",
        [](MeshInput& x) { x.layers[0].thickness_um = 60; },
        "/layers/0/thickness_um",
        "layer",
        "L1");
    bad_input(
        s,
        "cross_die_spot_id",
        [](MeshInput& x) {
            x.dies[1].power_W = 1;
            x.dies[1].spots.push_back({"S1", {161, 1, 170, 10}, 0.1});
        },
        "/dies/1/spots/0/spot_id",
        "spot",
        "S1");
    bad_input(
        s,
        "nan_power",
        [](MeshInput& x) { x.dies[0].power_W = nan; },
        "/dies/0/power_W",
        "die",
        "D1");
    bad_input(
        s,
        "inf_spot",
        [](MeshInput& x) { x.dies[0].spots[0].power_W = inf; },
        "/dies/0/spots/0/power_W",
        "spot",
        "S1");
    bad_input(
        s,
        "enclosed_overlap",
        [](MeshInput& x) {
            x.blocks[0].rect_um = {60, 50, 65, 55};
            x.blocks[1].rect_um = {10, 10, 120, 120};
        },
        "/material_blocks/1/rect_um",
        "block",
        "10");
    bad_input(
        s,
        "zero_width",
        [](MeshInput& x) { x.blocks[1].rect_um[2] = 160; },
        "/material_blocks/1/rect_um",
        "block",
        "10");
    bad_input(
        s,
        "negative_height",
        [](MeshInput& x) { x.dies[1].rect_um[1] = 240; },
        "/dies/1/rect_um",
        "die",
        "D2");
    bad_input(
        s,
        "zero_thickness",
        [](MeshInput& x) { x.layers[0].thickness_um = 0; },
        "/layers/0/thickness_um",
        "layer",
        "L1");
    bad_input(
        s,
        "nonfinite_extent",
        [](MeshInput& x) { x.footprint_um[0] = inf; },
        "/footprint_um/0",
        "case",
        "");
    bad_input(
        s,
        "nan_rect",
        [](MeshInput& x) { x.blocks[1].rect_um[0] = nan; },
        "/material_blocks/1/rect_um",
        "block",
        "10");
    bad_input(
        s,
        "outside_block",
        [](MeshInput& x) { x.blocks[1].rect_um[2] = 321; },
        "/material_blocks/1/rect_um",
        "block",
        "10");
    bad_input(
        s,
        "outside_die",
        [](MeshInput& x) { x.dies[1].rect_um[2] = 400; },
        "/dies/1/rect_um",
        "die",
        "D2");
    bad_input(
        s,
        "outside_spot",
        [](MeshInput& x) { x.dies[0].spots[0].rect_um[2] = 161; },
        "/dies/0/spots/0/rect_um",
        "spot",
        "S1");
    bad_input(
        s,
        "block_overlap",
        [](MeshInput& x) { x.blocks[1].rect_um[0] = 159; },
        "/material_blocks/1/rect_um",
        "block",
        "10");
    bad_input(
        s,
        "die_overlap",
        [](MeshInput& x) { x.dies[1].rect_um[0] = 80; },
        "/dies/1/rect_um",
        "die",
        "D2");
    bad_input(
        s,
        "block_die_overlap",
        [](MeshInput& x) { x.blocks[1].layer_id = "L2"; },
        "/material_blocks/1/rect_um",
        "block",
        "10");

    s.run("legal_contact", 24, [](Check& check) {
        auto input = coverage_input();
        input.blocks[0].rect_um[3] = 160; // same XY as D1 on the other layer
        input.blocks[1].layer_id = "L2";
        input.blocks[1].rect_um = {160, 160, 320, 240}; // face and edge contacts
        input.blocks[1].id = Id{9007199254740991};
        auto seed = coverage_seed();
        seed.y_m.insert(seed.y_m.begin() + 1, um(80));
        auto p = success(check, plan_mesh(input, seed, {}));
        check(p.block_source_id == std::vector<Id>{2, 0, 0, -1, -1, 0, 9007199254740991},
              "legal contacts, largest safe id and split background");
        check(p.block_region.at(1) == p.block_region.at(2), "split background has one region");
        check(p.block_bounds.at(1) == Bounds{2, 4, 0, 2, 0, 1} &&
                  p.block_bounds.at(2) == Bounds{0, 4, 2, 3, 0, 1},
              "y merge requires matching x range");
    });
    auto bad_seed = [&](const char* name, std::vector<double> x) {
        s.run(name, x.size(), [&](Check& check) {
            auto seed = coverage_seed();
            seed.x_m = x;
            rejected(check, plan_mesh(coverage_input(), seed, {}), "INPUT_INVALID");
        });
    };
    bad_seed("nan_axis", {0, nan, um(320)});
    bad_seed("inf_axis", {0, um(320), inf});
    bad_seed("duplicate_axis", {0, um(80), um(80), um(320)});
    bad_seed("descending_axis", {0, um(160), um(80), um(320)});
    bad_seed("outside_axis", {0, um(400)});
    bad_seed("volume_underflow", {0, std::numeric_limits<double>::denorm_min(), um(320)});
}

void tensors(Suite& s) {
    bad_input(
        s,
        "scalar_zero",
        [](MeshInput& x) { x.materials[0].values = {0}; },
        "/materials/0/k_W_mK",
        "material",
        "M1");
    bad_input(
        s,
        "scalar_nan",
        [](MeshInput& x) { x.materials[0].values = {nan}; },
        "/materials/0/k_W_mK",
        "material",
        "M1");
    auto bad_tensor = [&](const char* name, Material m, const char* field, const char* code) {
        bad_input(
            s, name, [&](MeshInput& x) { x.materials[1] = m; }, field, "material", "M2", code);
    };
    bad_tensor("diag_negative",
               {"M2", "diag3", {2, -1, 3}},
               "/materials/1/tensor/values_W_mK/1",
               "INPUT_INVALID");
    bad_tensor("diag_inf",
               {"M2", "diag3", {2, 1, inf}},
               "/materials/1/tensor/values_W_mK/2",
               "INPUT_INVALID");
    bad_tensor(
        "diag_length", {"M2", "diag3", {2, 1}}, "/materials/1/tensor/values_W_mK", "INPUT_INVALID");
    bad_tensor("off_diagonal",
               {"M2", "inplane2_kz", {3, 1, 3, 4}},
               "/materials/1/tensor/kind",
               "UNSUPPORTED");
    bad_tensor(
        "unknown_tensor", {"M2", "Diag3", {2, 1, 3}}, "/materials/1/tensor/kind", "UNSUPPORTED");
    for (auto mode : {"layer_xy", "inlayer_refined", "GLOBAL_STRUCTURED"})
        bad_input(
            s,
            mode,
            [&](MeshInput& x) { x.resolution_mode = mode; },
            "/selection_constraints/resolution_mode",
            "case",
            "",
            "UNSUPPORTED");
    bad_input(
        s,
        "block_evidence",
        [](MeshInput& x) { x.material_evidence.reset(); },
        "/material_evidence",
        "case",
        "");
    bad_input(
        s,
        "null_evidence",
        [](MeshInput& x) { x.material_evidence = "null"; },
        "/material_evidence",
        "case",
        "");
    for (auto kind : {"scalar", "diag3"})
        bad_input(
            s,
            std::string(kind) + "_evidence",
            [&](MeshInput& x) {
                x.blocks.clear();
                x.material_evidence.reset();
                x.materials[0].kind = kind;
                if (x.materials[0].kind == "diag3")
                    x.materials[0].values = {1, 2, 3};
            },
            "/material_evidence",
            "case",
            "");
    s.run("legacy_scalar", 16, [](Check& check) {
        auto input = coverage_input();
        input.blocks.clear();
        auto a = plan_mesh(input, coverage_seed(), {});
        auto supplied = input.material_evidence;
        input.material_evidence.reset();
        auto b = plan_mesh(input, coverage_seed(), {});
        check(success(check, std::move(a)).material_evidence == supplied, "optional evidence lost");
        check(!success(check, std::move(b)).material_evidence, "fabricated evidence");
    });
    s.run("tensor_order", 24, [](Check& check) {
        auto input = coverage_input();
        input.materials[1] = {"m1", "diag3", {8, 9, 10}};
        input.layers[1].material_id = "m1";
        for (auto& b : input.blocks)
            b.material_id = "m1";
        input.materials[2] = {"铜", "scalar", {45}};
        for (auto& d : input.dies)
            d.material_id = "铜";
        input.dies[1].id = "d1";
        std::reverse(input.materials.begin(), input.materials.end());
        auto p = success(check, plan_mesh(input, coverage_seed(), {}));
        check(p.tensors.size() == 3 && p.tensors[0].material_id == "M1" &&
                  p.tensors[1].material_id == "m1" && p.tensors[2].material_id == "铜",
              "UTF-8 order and case-sensitive identities");
        check(p.tensors[1].kind == 1 && p.tensors[2].kind == 0, "diag3/scalar kind");
        for (std::size_t i = 0; i < 3; ++i) {
            check(exact(p.tensors[1].diag[i], 8. + static_cast<double>(i)), "diag3 component");
            check(exact(p.tensors[2].diag[i], 45.), "scalar component");
        }
        check(p.block_tensor == std::vector<Id>{1, 1, 0, 2, 2, 1}, "remapped tensor indices");
        check(p.regions.at(p.block_region.at(4)).die_id == "d1", "case-sensitive die identity");
    });
}
} // namespace
void validation_tests(Suite& suite) {
    identities(suite);
    geometry(suite);
    tensors(suite);
}
} // namespace acceptance
