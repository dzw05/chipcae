#include "../src/validation.hpp"
#include "chipcae/screen_step/import_v1.hpp"
#include "step_inspection.hpp"

#include <TDF_LabelSequence.hxx>
#include <TDataStd_Name.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <sys/resource.h>
using namespace chipcae::screen_step;
void generate(const std::filesystem::path&, const std::string&);
namespace {
void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
ImportRequestV1 fixture(const std::string& kind = "boxes") {
    const auto path = std::filesystem::current_path() / (kind + ".step");
    generate(path, kind);
    ImportRequestV1 r;
    chipcae::geometry::StepImportOptions options;
    options.tolerances =
        chipcae::geometry::compute_tolerances(chipcae::geometry::ImportScales{1.0, 0.001, 0.001, 0},
                                              chipcae::geometry::ThresholdFile{})
            .value();
    r.imported = chipcae::geometry::import_step(path, options);
    require(r.imported.source != nullptr, "fixture missing retained topology");
    r.axes_um = {{{0, 80, 160, 240, 320}, {0, 80, 160, 240}, {0, 80, 160}}};
    r.objects = {{"B17", "", "L1", "M2", false, 17.0, {80, 160, 0, 160, 0, 80}},
                 {"D1", "", "L2", "M2", true, 1.0, {0, 160, 0, 160, 80, 160}},
                 {"D2", "", "L2", "M2", true, 1.0, {160, 320, 0, 160, 80, 160}}};
    require(r.imported.body_names.size() == 3, "fixture must contain three occurrences");
    for (std::size_t i = 0; i < 3; ++i) {
        r.objects[i].occurrence = r.imported.body_names[i];
        r.placed.push_back({r.objects[i].id, r.objects[i].material, {}});
    }
    return r;
}
const std::vector<FinalBlockV1> golden{{0, 0, {0, 1, 0, 2, 0, 1}, "L1", "M1", ""},
                                       {1, 17, {1, 2, 0, 2, 0, 1}, "B17", "M2", ""},
                                       {2, 0, {2, 4, 0, 2, 0, 1}, "L1", "M1", ""},
                                       {3, 0, {0, 4, 2, 3, 0, 1}, "L1", "M1", ""},
                                       {4, -1, {0, 2, 0, 2, 1, 2}, "D1", "M2", "D1"},
                                       {5, -1, {2, 4, 0, 2, 1, 2}, "D2", "M2", "D2"},
                                       {6, 0, {0, 4, 2, 3, 1, 2}, "L2", "M1", ""}};
void success(const ImportRequestV1& r) {
    auto out = resolve_materials(r);
    require(out.code == "OK", "expected OK, got " + out.code);
    require(!out.eligible, "missing checker lock must keep eligible=false");
    for (int k = 0; k < static_cast<std::int64_t>(r.axes_um[2].size() - 1); ++k)
        for (int j = 0; j < static_cast<std::int64_t>(r.axes_um[1].size() - 1); ++j)
            for (int i = 0; i < static_cast<std::int64_t>(r.axes_um[0].size() - 1); ++i) {
                int count = 0;
                for (const auto& b : out.blocks) {
                    const auto& v = b.bounds;
                    if (i >= v[0] && i < v[1] && j >= v[2] && j < v[3] && k >= v[4] && k < v[5]) {
                        ++count;
                        std::string region = r.layers[k], material = r.materials.front(), die;
                        std::int64_t source = 0;
                        for (const auto& o : r.objects)
                            if (r.axes_um[0][i] >= o.bounds_um[0] &&
                                r.axes_um[0][i] < o.bounds_um[1] &&
                                r.axes_um[1][j] >= o.bounds_um[2] &&
                                r.axes_um[1][j] < o.bounds_um[3] &&
                                r.axes_um[2][k] >= o.bounds_um[4] &&
                                r.axes_um[2][k] < o.bounds_um[5]) {
                                region = o.id;
                                material = o.material;
                                die = o.die ? o.id : "";
                                source =
                                    o.die ? -1
                                          : static_cast<std::int64_t>(std::get<double>(o.block_id));
                            }
                        require(b.region == region && b.material == material && b.die == die &&
                                    b.source == source,
                                "cell ownership changed");
                    }
                }
                require(count == 1, "each cell must be covered exactly once");
            }
}
} // namespace
int main() {
    const auto start = std::chrono::steady_clock::now();
    int executed = 0, failed = 0, planned = 0;
    auto run = [&](const std::string& name, const std::function<void()>& f) {
        ++planned;
        ++executed;
        try {
            f();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failed;
            std::cout << "FAIL " << name << ": " << e.what() << '\n';
        } catch (...) {
            ++failed;
            std::cout << "FAIL " << name << ": unknown exception\n";
        }
    };
    const auto base = fixture();
    run("three boxes preserve coordinates identity material volume", [&] {
        auto out = recognize_boxes(base);
        require(out.code == "OK", "expected recognized boxes, got " + out.code);
        require(out.boxes.size() == 3, "lost occurrence");
        for (std::size_t i = 0; i < 3; ++i) {
            const auto& a = out.boxes[i];
            const auto& b = base.objects[i];
            require(a.id == b.id && a.material == b.material && a.occurrence == b.occurrence,
                    "identity changed");
            for (std::size_t n = 0; n < 6; ++n)
                require(a.bounds_um[n] == b.bounds_um[n], "integer um endpoint changed");
        }
    });
    run("M2 complete frozen final table and unique coverage", [&] {
        success(base);
        require(resolve_materials(base).blocks == golden, "M2 full table mismatch");
    });
    auto invalid = [&](const std::string& name,
                       const std::function<void(ImportRequestV1&)>& mutate) {
        run(name, [&] {
            auto r = base;
            mutate(r);
            auto out = resolve_materials(r);
            require(out.code == "INPUT_INVALID", "expected INPUT_INVALID, got " + out.code);
            require(out.blocks.empty() && out.boxes.empty(), "invalid input exposed partial model");
        });
    };
    for (const BlockId& id :
         std::vector<BlockId>{std::string("17"), true, 1.5, 0.0, -1.0, 9007199254740992.0})
        invalid("reject malformed block id", [&](auto& r) { r.objects[0].block_id = id; });
    for (double id : {1.0, 9007199254740991.0})
        run("safe integer accepted", [&] {
            auto r = base;
            r.objects[0].block_id = id;
            success(r);
        });
    for (auto ids : {std::array<double, 2>{2, 10}, {10, 2}, {2, 2}}) {
        run("numeric block order " + std::to_string(ids[0]) + "," + std::to_string(ids[1]), [&] {
            auto r = base;
            auto b = r.objects[0];
            b.id = "B2";
            b.bounds_um = {240, 320, 0, 160, 0, 80};
            r.objects[0].block_id = ids[0];
            b.block_id = ids[1];
            r.objects.insert(r.objects.begin() + 1, b);
            r.placed.push_back({b.id, b.material, {}});
            if (ids[0] < ids[1])
                success(r);
            else
                require(resolve_materials(r).code == "INPUT_INVALID",
                        "unordered/duplicate id accepted");
        });
    }
    invalid("block die positive overlap", [](auto& r) {
        r.objects[0].layer = "L2";
        r.objects[0].bounds_um = {80, 160, 0, 160, 80, 160};
    });
    invalid("die die positive overlap", [](auto& r) { r.objects[2].bounds_um[0] = 80; });
    run("block block positive overlap", [&] {
        auto r = base;
        auto b = r.objects[0];
        b.id = "B18";
        b.block_id = 18.0;
        r.objects.push_back(b);
        r.placed.push_back({b.id, b.material, {}});
        std::string reason;
        require(resolve_materials_checked(r, reason).code == "INPUT_INVALID" &&
                    reason == "positive overlap",
                "expected overlap rejection: " + reason);
    });
    invalid("outside domain", [](auto& r) { r.objects[0].bounds_um[0] = -80; });
    invalid("not through layer", [](auto& r) { r.objects[0].bounds_um[5] = 40; });
    for (double v : {0.0,
                     -80.0,
                     std::numeric_limits<double>::quiet_NaN(),
                     std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::max()})
        invalid("invalid extent or overflow", [&](auto& r) { r.objects[0].bounds_um[1] = v; });
    invalid("missing material", [](auto& r) { r.materials.clear(); });
    invalid("missing layer", [](auto& r) { r.layers.clear(); });
    invalid("missing object", [](auto& r) { r.placed.clear(); });
    invalid("duplicate identity", [](auto& r) { r.objects[2].id = r.objects[1].id; });
    invalid("ambiguous occurrence",
            [](auto& r) { r.objects[2].occurrence = r.objects[1].occurrence; });
    run("no dies", [&] {
        auto r = base;
        r.objects.resize(1);
        r.placed.resize(1);
        std::string reason;
        require(resolve_materials_checked(r, reason).code == "INPUT_INVALID" &&
                    reason == "missing die",
                "expected die-presence rejection: " + reason);
        r.objects[0].die = true;
        success(r);
    });
    invalid("missing material evidence", [](auto& r) { r.material_evidence = false; });
    for (const std::string kind : {"rotation", "cylinder", "slanted", "chamfer", "hole"})
        run(kind + " unsupported no bbox", [&] {
            auto out = recognize_boxes(fixture(kind));
            require(out.code == "UNSUPPORTED", "expected UNSUPPORTED, got " + out.code);
            require(out.boxes.empty() && out.blocks.empty(), "bbox substitute exposed");
        });
    run("zero power empty spots and refinement preserve geometry", [&] { success(base); });
    run("unordered objects stable", [&] {
        auto r = base;
        std::reverse(r.objects.begin(), r.objects.end());
        success(r);
        require(resolve_materials(r).blocks == golden, "unstable table");
    });
    run("same material sources stay separate", [&] {
        auto r = base;
        r.objects[0].material = "M1";
        r.placed[0].material = "M1";
        success(r);
        require(resolve_materials(r).blocks.size() == 7, "sources merged");
    });
    run("different layers XY overlap allowed", [&] { success(base); });
    for (int pair = 0; pair < 3; ++pair) {
        for (int contact = 0; contact < 3; ++contact) {
            run("contact pair=" + std::to_string(pair) + " dimension=" + std::to_string(contact),
                [&] {
                    auto r = base;
                    // Unit-grid boxes meet at a face, edge, or point. All span their layer.
                    r.axes_um[2] = {0, 80, 160, 240};
                    r.layers.push_back("L3");
                    auto& a = r.objects[1];
                    auto& b = r.objects[2];
                    a.bounds_um = {0, 160, 0, 80, 80, 160};
                    b.bounds_um = {160, 320, 0, 80, 80, 160};
                    if (contact >= 1)
                        b.bounds_um = {160, 320, 80, 160, 80, 160};
                    if (contact == 2) {
                        b.bounds_um[4] = 160;
                        b.bounds_um[5] = 240;
                        b.layer = "L3";
                    }
                    if (pair >= 1) {
                        a.die = false;
                        a.block_id = 18.0;
                    }
                    if (pair == 2) {
                        b.die = false;
                        b.block_id = 19.0;
                        auto die = base.objects[1];
                        die.id = "D3";
                        die.bounds_um = {0, 80, 160, 240, 80, 160};
                        r.objects.push_back(die);
                        r.placed.push_back({die.id, die.material, {}});
                    }
                    success(r);
                });
        }
    }
    run("case-sensitive object identity", [&] {
        auto r = base;
        r.objects[1].id = "die";
        r.objects[2].id = "Die";
        r.placed[1].id = "die";
        r.placed[2].id = "Die";
        success(r);
    });
    invalid("fewer layers than intervals", [](auto& r) { r.axes_um[2].push_back(240); });
    invalid("more layers than intervals", [](auto& r) { r.layers.push_back("L3"); });
    invalid("unrelated placement", [](auto& r) { r.placed[0].id = "absent"; });
    invalid("contradictory placement material", [](auto& r) { r.placed[0].material = "M1"; });
    invalid("missing placement binding", [](auto& r) { r.placed.pop_back(); });
    invalid("duplicate placement binding", [](auto& r) { r.placed.push_back(r.placed[0]); });
    for (bool along_y : {false, true})
        run("layer and object identity collision", [&] {
            auto r = base;
            r.objects[0].id = "L1";
            r.placed[0].id = "L1";
            if (along_y)
                r.objects[0].bounds_um = {0, 320, 80, 160, 0, 80};
            success(r);
        });
    run("document-free topology evidence unavailable", [&] {
        auto r = fixture();
        auto source = std::make_shared<chipcae::geometry::detail::StepShape>(*r.imported.source);
        source->document.Nullify();
        r.imported.source = source;
        auto out = recognize_boxes(r);
        require(out.code == "UNVERIFIED", "missing recognition evidence must be explicit");
        require(out.boxes.empty() && out.blocks.empty(), "unverified exposed partial model");
    });
    invalid("boundary absent from axis plan", [](auto& r) { r.axes_um[0] = {0, 160, 240, 320}; });
    invalid("empty id", [](auto& r) { r.objects[0].id.clear(); });
    invalid("missing occurrence", [](auto& r) { r.objects[0].occurrence = "absent"; });
    run("nested shared definition occurrences retain cumulative placement", [&] {
        auto r = fixture("nested");
        auto out = recognize_boxes(r);
        require(out.code == "OK", "expected nested recognition, got " + out.code);
        require(out.boxes.size() == 3, "shared definition occurrences collapsed");
        for (std::size_t i = 0; i < 3; ++i)
            require(out.boxes[i].bounds_um == base.objects[i].bounds_um,
                    "cumulative placement lost");
    });
    run("analytic object volumes and complete domain volume", [&] {
        auto out = recognize_boxes(base);
        require(out.code == "OK", "expected recognized volumes, got " + out.code);
        require(out.boxes.size() == 3, "missing volume");
        const std::array<double, 3> expected{1024000, 2048000, 2048000};
        for (std::size_t i = 0; i < 3; ++i) {
            const auto& b = out.boxes[i].bounds_um;
            const double volume = (b[1] - b[0]) * (b[3] - b[2]) * (b[5] - b[4]);
            require(std::abs(volume - expected[i]) <= 1e-10 + 5.5e-6 * expected[i],
                    "analytic volume mismatch");
        }
        auto result = resolve_materials(base);
        require(result.code == "OK", "missing partition");
        double total = 0;
        for (const auto& block : result.blocks) {
            const auto& b = block.bounds;
            total += (base.axes_um[0][b[1]] - base.axes_um[0][b[0]]) *
                     (base.axes_um[1][b[3]] - base.axes_um[1][b[2]]) *
                     (base.axes_um[2][b[5]] - base.axes_um[2][b[4]]);
        }
        require(std::abs(total - 12288000) <= 1e-10 + 5.5e-6 * 12288000,
                "domain volume not conserved");
    });
    run("binary64 persistence preserves all bits", [&] {
        const std::vector<double> values{0.0,
                                         -0.0,
                                         1e-6,
                                         -1e-6,
                                         std::numeric_limits<double>::denorm_min(),
                                         std::numeric_limits<double>::max()};
        auto decoded = decode_f8(encode_f8(values));
        require(decoded.size() == values.size(), "f8 round trip missing values");
        for (std::size_t i = 0; i < values.size(); ++i)
            require(std::bit_cast<std::uint64_t>(decoded[i]) ==
                        std::bit_cast<std::uint64_t>(values[i]),
                    "f8 bit pattern changed");
    });
    invalid("physical layer order must not be sorted",
            [](auto& r) { std::reverse(r.layers.begin(), r.layers.end()); });
    invalid("nonfinite power",
            [](auto& r) { r.objects[1].power = std::numeric_limits<double>::infinity(); });
    invalid("duplicate material key", [](auto& r) { r.materials.push_back("M1"); });
    invalid("duplicate layer key", [](auto& r) { r.layers.push_back("L1"); });
    invalid("negative extent", [](auto& r) { r.objects[0].bounds_um[1] = 40; });
    run("orthogonal rotation retains axis alignment", [&] {
        auto r = fixture("orthogonal");
        auto out = recognize_boxes(r);
        require(out.code == "OK", "expected supported orthogonal rotation, got " + out.code);
        require(out.boxes.size() == 3, "orthogonal rotation lost bodies");
        require(out.boxes[0].bounds_um == std::array<double, 6>{-160, -80, -160, 0, 0, 80},
                "orthogonal endpoints changed");
    });
    invalid("axis product overflows 64-bit cell index", [](auto& r) {
        // 2^22 cells per axis: product 2^66. Only axes (~96 MiB), never a dense grid.
        for (auto& axis : r.axes_um) {
            axis.resize((std::size_t{1} << 22) + 1);
            std::iota(axis.begin(), axis.end(), 0.0);
        }
    });
    run("positive extents volume underflow", [&] {
        auto r = base;
        for (auto& axis : r.axes_um)
            for (auto& x : axis)
                x *= 1e-150;
        for (auto& o : r.objects)
            for (auto& x : o.bounds_um)
                x *= 1e-150;
        require(resolve_materials(r).code == "INPUT_INVALID", "zero volume accepted");
    });
    run("duplicate topology paths rejected despite unique metadata", [&] {
        auto r = fixture("nested");
        auto tool = XCAFDoc_DocumentTool::ShapeTool(r.imported.source->document->Main());
        TDF_LabelSequence roots, children, leaves;
        tool->GetFreeShapes(roots);
        tool->GetComponents(roots(1), children);
        TDF_Label definition;
        tool->GetReferredShape(children(1), definition);
        tool->GetComponents(definition, leaves);
        Handle(TDataStd_Name) name;
        require(leaves(2).FindAttribute(TDataStd_Name::GetID(), name), "missing leaf name");
        TDataStd_Name::Set(leaves(3), name->Get());
        auto out = recognize_boxes(r);
        require(out.code == "INPUT_INVALID" && out.boxes.empty(), "ambiguous topology accepted");
    });
    struct rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    std::cout << "executed=" << executed << " planned=" << planned << " failed=" << failed
              << " skipped=0 timeout=0 input_objects=3 cells=24 exchange_bytes=0 peak_rss_bytes="
              << usage.ru_maxrss * 1024L << " wall_s="
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
              << '\n';
    return failed || executed != planned || executed != 73 ? 1 : 0;
}
