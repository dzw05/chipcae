#include <algorithm>
#include <bit>
#include <chipcae/geometry/ecad/screen_layers/v1.hpp>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <sys/resource.h>

namespace ec = chipcae::geometry::ecad;
namespace sl = ec::screen_layers;
namespace {
void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
void bits(double a, double b) {
    require(std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b),
            "binary64 mismatch (no display rounding or tolerance admission)");
}
void auxiliary(double a, double b) {
    require(std::abs(a - b) <= 1e-10 + 5.5e-6 * std::abs(b), "auxiliary tolerance exceeded");
}
void copper_volume(double volume_m3, std::int64_t area_um2) {
    // Integer synthetic area times the independent 80 um thickness, expressed in um^3.
    // Eight binary64 rounding epsilons cover the SI multiplications and unit conversion.
    const double reference_um3 = static_cast<double>(area_um2 * 80);
    const double actual_um3 = volume_m3 * 1e18;
    const double rounding_um3 = 8 * std::numeric_limits<double>::epsilon() * reference_um3;
    require(std::isfinite(actual_um3) && std::abs(actual_um3 - reference_um3) <= rounding_um3,
            "synthetic copper volume rounding bound exceeded (um^3)");
}
ec::Polygon rect(std::int64_t x0, std::int64_t y0, std::int64_t x1, std::int64_t y1) {
    return {{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}};
}
struct Input {
    ec::EcadModel model;
    sl::AdaptContextV1 context;
};
Input fixture(const std::filesystem::path& dir, int count = 3) {
    Input f;
    f.model.id = "synthetic";
    f.model.outline = rect(0, 0, 320, 240);
    f.context.material_map = {dir / "material-map.json",
                              "614011b03b97f464f69fbfdee4e98f1d42d93525bdc776a90e98e63805381bb7"};
    f.context.materials = {{"fr4_eq"}, {"cu"}};
    for (int i = 0; i < count; ++i) {
        ec::EcadLayer l;
        l.name = "L" + std::to_string(i + 1);
        l.material = i == 1 && count == 3 ? "CU" : "FR4";
        l.copper = i == 1 && count == 3;
        l.function = l.copper ? "CONDUCTOR" : "DIELECTRIC";
        l.thickness_m = l.copper ? 80.0 * 1e-6 : 40.0 * 1e-6;
        if (l.copper)
            l.polygons = {rect(0, 0, 320, 240)};
        f.model.layers.push_back(l);
        f.context.physical_order.push_back(l.name);
        f.context.expected_layers.push_back(l.name);
        f.context.sources.push_back(
            {l.name,
             i + 1,
             "source.txt:" + std::to_string(i + 1),
             {dir / "source.txt",
              "7906e0ff7a82c8f14568ecfb5c852cf01c8d27442a1796f85309976143f46eb4"},
             std::vector<ec::Polygon>{}});
    }
    sl::EvidenceV1 e;
    const std::vector<std::pair<std::string, std::string>> evidence_files{
        {"layout", "233b89111ec98cc8887059470e236e94ea5294e498745ebd53ebab727e714b0a"},
        {"equivalent", "34b2f65e628c6e7973997913569a97efaccd9b9482435704285816e1fd36db90"},
        {"projection", "e132736d59325c78fbae287b60365548959fadd741ae93d54cb41954da033b89"},
        {"recovery", "f3aa05e1fad379cb44a0f1aa9063ca635c3817a0d3386ba3f19a7d5d111432e6"}};
    std::string prior;
    for (const auto& [field, digest] : evidence_files) {
        sl::EvidenceRecordV1 r{"synthetic/1", field + "-evidence.txt", digest, {}};
        if (!prior.empty())
            r.depends_on.push_back(prior);
        e.records.emplace_back(field, r);
        prior = digest;
    }
    e.applicability = "synthetic rectangular functional test only";
    e.risks = std::vector<std::string>{
        "Numerical acceptance lacks approved evidence and dual signatures"};
    f.context.material_evidence = e;
    f.context.x_um = {0, 80, 160, 240, 320};
    f.context.y_um = {0, 80, 160, 240};
    f.context.dies = {{"fixture-die", "L1", "cu", {0, 0, 80, 80}, 0, {}}};
    return f;
}
sl::ProjectionV1 accepted(const Input& f) {
    const auto r = sl::adapt_v1(f.model, f.context);
    std::string details;
    for (const auto& d : r.diagnostics)
        details += d.code + ":" + d.field + ":" + d.reason + ";";
    require(r.projection.has_value(), "expected complete projection; " + details);
    require(r.diagnostics.empty(), "accepted output has rejection diagnostics");
    require(!r.projection->eligible, "synthetic evidence cannot authorize screening");
    require(r.projection->numerical_status == "UNVERIFIED", "unsigned numerical gate promoted");
    return *r.projection;
}
void rejected(const Input& f,
              const std::string& source,
              const std::string& field,
              const std::string& code = "INPUT_INVALID") {
    const auto r = sl::adapt_v1(f.model, f.context);
    require(!r.projection, "invalid input returned partial/complete projection");
    require(std::any_of(r.diagnostics.begin(),
                        r.diagnostics.end(),
                        [&](const auto& d) {
                            return d.code == code && d.source == source && d.field == field &&
                                   !d.reason.empty();
                        }),
            "missing " + code + " diagnostic at " + source + " field=" + field);
}
Input m2(const std::filesystem::path& dir) {
    auto f = fixture(dir, 2);
    f.context.material_blocks = {{std::int64_t{17}, "L1", "fr4_eq", {80, 0, 160, 160}}};
    f.context.dies = {{"D1", "L2", "cu", {0, 0, 160, 160}, 0.08, {}},
                      {"D2", "L2", "cu", {160, 0, 320, 160}, 0, {}}};
    return f;
}
std::vector<sl::PartitionV1> expected_m2(const std::filesystem::path& dir) {
    std::ifstream in(dir / "m2-expected.txt");
    std::vector<sl::PartitionV1> rows;
    sl::PartitionV1 row;
    std::string die;
    while (in >> row.block_id >> row.bounds[0] >> row.bounds[1] >> row.bounds[2] >> row.bounds[3] >>
           row.bounds[4] >> row.bounds[5] >> row.source_id >> row.layer >> die) {
        row.die_id = die == "-" ? std::nullopt : std::optional<std::string>{die};
        row.material = row.die_id ? "cu" : "fr4_eq";
        rows.push_back(row);
    }
    require(rows.size() == 7, "missing handwritten seven-row M2 oracle");
    return rows;
}
void check_m2(const sl::ProjectionV1& p, const std::filesystem::path& dir) {
    require(p.partitions == expected_m2(dir), "M2 bounds/source/region/die seven-row mismatch");
    // Independently reconstruct all cells: each has exactly one provenance owner.
    for (std::int64_t k = 0; k < 2; ++k)
        for (std::int64_t j = 0; j < 3; ++j)
            for (std::int64_t i = 0; i < 4; ++i) {
                int owners = 0;
                for (const auto& r : p.partitions)
                    owners += i >= r.bounds[0] && i < r.bounds[1] && j >= r.bounds[2] &&
                              j < r.bounds[3] && k >= r.bounds[4] && k < r.bounds[5];
                require(owners == 1, "partition gap or overlapping volume");
            }
}
void coverage(const Input& f, bool opening) {
    const auto p = accepted(f);
    require(p.coverage.size() == 1, "copper coverage missing");
    const auto& c = p.coverage.front();
    const std::int64_t area = 320 * 240 - (opening ? 80 * 80 : 0);
    require(c.layer == "L2" && c.copper_area_dbu2 == area, "integer copper union area mismatch");
    copper_volume(c.copper_volume_m3, area);
    require(!c.copper_rectangles_dbu.empty(), "missing evidenced rectangular copper projection");
    std::int64_t sum = 0;
    for (std::size_t i = 0; i < c.copper_rectangles_dbu.size(); ++i) {
        const auto& r = c.copper_rectangles_dbu[i];
        require(r[0] >= 0 && r[1] >= 0 && r[2] <= 320 && r[3] <= 240 && r[2] > r[0] && r[3] > r[1],
                "invalid copper rectangle");
        sum += (r[2] - r[0]) * (r[3] - r[1]);
        if (opening)
            require(std::max(r[0], std::int64_t{80}) >= std::min(r[2], std::int64_t{160}) ||
                        std::max(r[1], std::int64_t{80}) >= std::min(r[3], std::int64_t{160}),
                    "copper material intersects window");
        for (std::size_t j = 0; j < i; ++j) {
            const auto& s = c.copper_rectangles_dbu[j];
            require(std::max(r[0], s[0]) >= std::min(r[2], s[2]) ||
                        std::max(r[1], s[1]) >= std::min(r[3], s[3]),
                    "copper double volume");
        }
    }
    require(sum == area, "rectangular projection does not conserve integer area");
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3)
        return 2;
    const std::filesystem::path dir = argv[1], output = argv[2];
    const auto start = std::chrono::steady_clock::now();
    std::set<std::string> executed, expected;
    std::ifstream manifest(dir / "coverage-manifest.txt");
    std::string name;
    while (manifest >> name)
        require(expected.insert(name).second, "duplicate fixture manifest case");
    int failed = 0;
    std::size_t scale = 0;
    auto run = [&](const std::string& id, const std::function<void()>& test) {
        try {
            require(executed.insert(id).second, "duplicate executed case");
            test();
            std::cout << "PASS " << id << '\n';
        } catch (const std::exception& e) {
            ++failed;
            std::cerr << "FAIL " << id << ": " << e.what() << '\n';
        }
        ++scale;
    };
    run("R1.no_dies", [&] {
        auto f = m2(dir);
        f.context.dies.clear();
        rejected(f, "synthetic", "dies");
    });
    for (const std::string mutation :
         {"records", "flat_z", "negative_thickness", "flat_axis", "missing_risks", "missing_die"})
        run("R2.archive." + mutation, [&] {
            auto p = accepted(m2(dir));
            if (mutation == "records")
                p.material_evidence.records.clear();
            if (mutation == "flat_z")
                p.z_m[1] = p.z_m[0];
            if (mutation == "negative_thickness")
                p.layers[0].thickness_m = -40e-6;
            if (mutation == "flat_axis")
                p.x_m[1] = p.x_m[0];
            if (mutation == "missing_risks")
                p.material_evidence.risks.reset();
            if (mutation == "missing_die")
                p.dies.clear();
            const auto r = sl::deserialize_v1(sl::serialize_v1(p));
            require(!r.projection && !r.diagnostics.empty(),
                    "checksum-correct illegal archive accepted");
        });
    for (const std::string mutation : {"missing_coverage",
                                       "missing_layout",
                                       "missing_openings",
                                       "extra_coverage",
                                       "duplicate_coverage",
                                       "wrong_source",
                                       "wrong_block_layer",
                                       "wrong_block_range",
                                       "unknown_source",
                                       "max_z",
                                       "min_z",
                                       "end_z"})
        run("R2.restore." + mutation, [&] {
            auto p = mutation == "wrong_source" || mutation == "wrong_block_layer" ||
                             mutation == "wrong_block_range" || mutation == "unknown_source"
                         ? accepted(m2(dir))
                         : accepted(fixture(dir));
            if (mutation == "missing_coverage" || mutation == "missing_layout")
                p.coverage.clear();
            if (mutation == "missing_layout") {
                p.material_evidence.records[0].second.reset();
                p.material_evidence.records[1].second->depends_on.clear();
                p.material_evidence.risks->push_back("missing-layout: no copper layout");
            }
            if (mutation == "missing_openings")
                p.sources[1].openings.reset();
            if (mutation == "extra_coverage")
                p.coverage[0].layer = p.layers[0].source;
            if (mutation == "duplicate_coverage")
                p.coverage.push_back(p.coverage[0]);
            if (mutation == "wrong_source" || mutation == "unknown_source") {
                auto it = std::find_if(p.partitions.begin(),
                                       p.partitions.end(),
                                       [](const auto& row) { return row.source_id == 17; });
                require(it != p.partitions.end(), "missing block 17 control");
                it->source_id = mutation == "wrong_source" ? 0 : 18;
            }
            if (mutation == "wrong_block_layer")
                p.material_blocks[0].layer = p.layers.back().source;
            if (mutation == "wrong_block_range")
                p.material_blocks[0].rect_um[2] = p.material_blocks[0].rect_um[0];
            if (mutation == "max_z")
                p.partitions[0].bounds[4] = std::numeric_limits<std::int64_t>::max();
            if (mutation == "min_z")
                p.partitions[0].bounds[4] = std::numeric_limits<std::int64_t>::min();
            if (mutation == "end_z")
                p.partitions[0].bounds[4] = static_cast<std::int64_t>(p.layers.size());
            const auto r = sl::deserialize_v1(sl::serialize_v1(p));
            require(!r.projection && !r.diagnostics.empty(), "illegal restore accepted");
        });
    run("R2.restore.no_copper", [&] {
        auto f = fixture(dir, 2);
        f.context.material_evidence->records[0].second.reset();
        f.context.material_evidence->records[1].second->depends_on.clear();
        f.context.material_evidence->risks->push_back("missing-layout: no copper layout");
        const auto p = accepted(f);
        const auto r = sl::deserialize_v1(sl::serialize_v1(p));
        require(r.projection && r.diagnostics.empty(), "legal copper-free archive rejected");
    });
    for (const std::string mutation : {"zero", "missed_window", "wrong_unit"})
        run("R3.volume." + mutation, [&] {
            constexpr std::int64_t area = 320 * 240 - 80 * 80;
            double value = 0;
            if (mutation == "missed_window")
                value = 320.0 * 240 * 80 * 1e-18;
            if (mutation == "wrong_unit")
                value = static_cast<double>(area * 80) * 1e-12;
            bool detected = false;
            try {
                copper_volume(value, area);
            } catch (const std::exception&) {
                detected = true;
            }
            require(detected, "invalid synthetic copper volume escaped oracle");
        });
    run("R4.nested_union", [&] {
        auto f = fixture(dir);
        f.model.layers[1].polygons.push_back(rect(10, 10, 70, 70));
        coverage(f, false);
    });
    run("R4.real_boundary", [&] {
        auto f = fixture(dir);
        f.model.layers[1].polygons = {rect(10, 10, 70, 70)};
        rejected(f, "source.txt:2", "polygons", "UNSUPPORTED");
    });
    run("R5.mask_window", [&] {
        auto f = fixture(dir);
        f.model.layers[0].function = "SOLDERMASK";
        f.context.sources[0].openings = {rect(80, 80, 160, 160)};
        rejected(f, "source.txt:1", "openings", "UNSUPPORTED");
    });
    run("R6.same_material_origins", [&] {
        auto f = fixture(dir);
        f.model.layers[1].polygons = {rect(0, 0, 320, 80)};
        f.context.material_map = {
            dir / "same-material-map.json",
            "55d31dd119d4e9dbc60af6f09e939267925b168c17bb8323055cbdccb6aad048"};
        rejected(f, "source.txt:2", "material", "UNSUPPORTED");
    });
    run("A1.layers", [&] {
        const auto f = fixture(dir);
        const auto p = accepted(f);
        require(p.layers.size() == 3 && p.z_m.size() == 4, "A1 layer/boundary count");
        for (std::size_t i = 0; i < 3; ++i) {
            require(p.z_m[i + 1] > p.z_m[i], "nonincreasing z");
            bits(p.layers[i].thickness_m, f.model.layers[i].thickness_m);
            auxiliary(p.z_m[i + 1] - p.z_m[i], f.model.layers[i].thickness_m);
            require(p.layers[i].source == f.model.layers[i].name &&
                        p.layers[i].material == "fr4_eq",
                    "lost source/material association");
        }
        require(p.layers[1].metal == "cu", "copper material identity lost");
    });
    auto negative = [&](const std::string& id,
                        const std::function<void(Input&)>& mutate,
                        const std::string& source,
                        const std::string& field,
                        const std::string& code = "INPUT_INVALID") {
        run(id, [&] {
            auto f = fixture(dir);
            mutate(f);
            rejected(f, source, field, code);
        });
    };
    negative(
        "A2.thickness",
        [](auto& f) { f.model.layers[1].thickness_m = 0; },
        "source.txt:2",
        "thickness_m");
    negative(
        "A2.material",
        [](auto& f) { f.model.layers[1].material.clear(); },
        "source.txt:2",
        "material");
    negative(
        "A2.number", [](auto& f) { f.context.sources[1].number = 1; }, "source.txt:2", "number");
    run("A3.permutation", [&] {
        auto f = fixture(dir);
        const auto a = accepted(f);
        std::reverse(f.model.layers.begin(), f.model.layers.end());
        require(sl::serialize_v1(a) == sl::serialize_v1(accepted(f)) &&
                    !sl::serialize_v1(a).empty(),
                "storage permutation changes serialization");
    });
    negative(
        "A3.missing",
        [](auto& f) { f.model.layers.pop_back(); },
        "source.txt:3",
        "expected_layers");
    negative(
        "A3.endpoint",
        [](auto& f) {
            ec::Via v;
            v.id = "V1";
            v.start_layer = "L1";
            v.end_layer = "absent";
            f.model.vias.push_back(v);
        },
        "V1",
        "end_layer");
    run("A4.units", [&] {
        const auto p = accepted(fixture(dir));
        const std::array<double, 4> z{
            0, 40.0 * 1e-6, 40.0 * 1e-6 + 80.0 * 1e-6, (40.0 * 1e-6 + 80.0 * 1e-6) + 40.0 * 1e-6};
        require(p.z_m.size() == z.size(), "z count");
        for (std::size_t i = 0; i < z.size(); ++i)
            bits(p.z_m[i], z[i]);
    });
    for (const int n : {1, 2, 10, 11})
        run("A4.count." + std::to_string(n), [&] {
            const auto f = fixture(dir, n);
            if (n == 2 || n == 10)
                require(accepted(f).layers.size() == static_cast<std::size_t>(n), "dropped layer");
            else
                rejected(f, "synthetic", "layers");
        });
    for (const int t : {0, 39, 41, 79, 81})
        negative(
            "A4.thickness." + std::to_string(t),
            [=](auto& f) { f.model.layers[1].thickness_m = static_cast<double>(t) * 1e-6; },
            "source.txt:2",
            "thickness_m");
    for (const int t : {40, 80})
        for (const int sign : {-1, 1})
            negative(
                "A4.adjacent." + std::to_string(t) + "." + std::to_string(sign),
                [=](auto& f) {
                    f.model.layers[1].thickness_m =
                        std::nextafter(static_cast<double>(t) * 1e-6,
                                       sign < 0 ? 0.0 : std::numeric_limits<double>::infinity());
                },
                "source.txt:2",
                "thickness_m");
    run("A4.solid", [&] { coverage(fixture(dir), false); });
    run("A4.window", [&] {
        auto f = fixture(dir);
        f.context.sources[1].openings = {rect(80, 80, 160, 160)};
        coverage(f, true);
    });
    run("A4.union", [&] {
        auto f = fixture(dir);
        f.model.layers[1].polygons.push_back(rect(0, 0, 160, 240));
        coverage(f, false);
    });
    negative(
        "A4.openings_missing",
        [](auto& f) { f.context.sources[1].openings.reset(); },
        "source.txt:2",
        "openings");
    run("A5.M2", [&] {
        auto f = m2(dir);
        const auto p = accepted(f);
        check_m2(p, dir);
        require(p.material_blocks == f.context.material_blocks,
                "original blocks replaced by audit partitions");
        require(p.material_evidence == *f.context.material_evidence, "evidence changed");
    });
    // Mutate a valid returned table: the same oracle must detect each listed corruption.
    for (const std::string mutation : {"row_source", "merge", "wrong_die", "drop", "duplicate"})
        run("A5.oracle." + mutation, [&] {
            auto p = accepted(m2(dir));
            check_m2(p, dir);
            if (mutation == "row_source")
                p.partitions[1].source_id = 1;
            if (mutation == "merge") {
                p.partitions[0].bounds[1] = 2;
                p.partitions.erase(p.partitions.begin() + 1);
            }
            if (mutation == "wrong_die")
                p.partitions[1].die_id = "D1";
            if (mutation == "drop")
                p.partitions.erase(p.partitions.begin() + 1);
            if (mutation == "duplicate")
                p.partitions.push_back(p.partitions[1]);
            bool caught = false;
            try {
                check_m2(p, dir);
            } catch (const std::runtime_error&) {
                caught = true;
            }
            require(caught, "M2 oracle accepted corruption");
        });
    auto m2negative = [&](const std::string& id,
                          const std::function<void(Input&)>& mutate,
                          const std::string& field) {
        run(id, [&] {
            auto f = m2(dir);
            mutate(f);
            rejected(f, "material_blocks[0]", field);
        });
    };
    m2negative("A5.id_string", [](auto& f) { f.context.material_blocks[0].id = "17"; }, "block_id");
    m2negative(
        "A5.id_zero",
        [](auto& f) { f.context.material_blocks[0].id = std::int64_t{0}; },
        "block_id");
    m2negative(
        "A5.id_unsafe",
        [](auto& f) { f.context.material_blocks[0].id = std::int64_t{9007199254740992LL}; },
        "block_id");
    m2negative(
        "A5.id_duplicate",
        [](auto& f) { f.context.material_blocks.push_back(f.context.material_blocks[0]); },
        "block_id");
    m2negative(
        "A5.id_order",
        [](auto& f) {
            auto b = f.context.material_blocks[0];
            b.id = std::int64_t{2};
            b.rect_um = {240, 0, 320, 160};
            f.context.material_blocks[0].id = std::int64_t{10};
            f.context.material_blocks.push_back(b);
        },
        "block_id");
    m2negative("A5.overlap", [](auto& f) { f.context.material_blocks[0].layer = "L2"; }, "rect_um");
    for (const std::string field :
         {"layout", "equivalent", "projection", "recovery", "applicability", "risks"})
        negative(
            "E.remove." + field,
            [=](auto& f) {
                auto& e = *f.context.material_evidence;
                if (field == "applicability")
                    e.applicability.clear();
                else if (field == "risks")
                    e.risks.reset();
                else
                    std::erase_if(e.records, [&](const auto& r) { return r.first == field; });
            },
            "material_evidence",
            field);
    negative(
        "E.null",
        [](auto& f) { f.context.material_evidence.reset(); },
        "material_evidence",
        "material_evidence");
    negative(
        "E.recovery_null",
        [](auto& f) { f.context.material_evidence->records[3].second.reset(); },
        "material_evidence",
        "recovery");
    negative(
        "E.layout_null_copper",
        [](auto& f) { f.context.material_evidence->records[0].second.reset(); },
        "material_evidence",
        "layout");
    run("E.layout_null_allowed", [&] {
        auto f = fixture(dir, 2);
        f.context.material_evidence->records[0].second.reset();
        f.context.material_evidence->records[1].second->depends_on.clear();
        f.context.material_evidence->risks->push_back("missing-layout: no copper layout");
        require(accepted(f).material_evidence == *f.context.material_evidence,
                "null layout/risk lost");
    });
    negative(
        "E.digest",
        [](auto& f) {
            f.context.material_evidence->records[1].second->sha256 = std::string(64, '0');
        },
        "material_evidence",
        "equivalent.sha256");
    negative(
        "E.dependency",
        [](auto& f) {
            f.context.material_evidence->records[2].second->depends_on = {std::string(64, '0')};
        },
        "material_evidence",
        "projection.depends_on");
    negative(
        "E.duplicate",
        [](auto& f) {
            f.context.material_evidence->records.push_back(f.context.material_evidence->records[0]);
        },
        "material_evidence",
        "layout");
    run("E.roundtrip", [&] {
        const auto p = accepted(fixture(dir));
        const auto bytes = sl::serialize_v1(p);
        require(!bytes.empty(), "empty serialization");
        const auto r = sl::deserialize_v1(bytes);
        require(r.projection.has_value(), "roundtrip rejected");
        require(sl::serialize_v1(*r.projection) == bytes, "roundtrip bytes differ");
        require(r.projection->material_evidence == p.material_evidence,
                "evidence dependency/version order changed");
        require(r.projection->z_m.size() == p.z_m.size(), "roundtrip z size");
        for (std::size_t i = 0; i < p.z_m.size(); ++i)
            bits(r.projection->z_m[i], p.z_m[i]);
    });
    for (const std::string value : {"nan", "inf", "negative"}) {
        negative(
            "B.thickness." + value,
            [=](auto& f) {
                f.model.layers[1].thickness_m =
                    value == "nan"   ? std::numeric_limits<double>::quiet_NaN()
                    : value == "inf" ? std::numeric_limits<double>::infinity()
                                     : -40e-6;
            },
            "source.txt:2",
            "thickness_m");
        negative(
            "B.dbu." + value,
            [=](auto& f) {
                f.model.dbu_m = value == "nan"   ? std::numeric_limits<double>::quiet_NaN()
                                : value == "inf" ? std::numeric_limits<double>::infinity()
                                                 : -1e-6;
            },
            "synthetic",
            "dbu_m");
    }
    negative("B.empty", [](auto& f) { f.model.layers.clear(); }, "synthetic", "layers");
    negative(
        "B.duplicate_layer",
        [](auto& f) { f.model.layers[1].name = "L1"; },
        "source.txt:2",
        "name");
    negative(
        "B.order_missing",
        [](auto& f) { f.context.physical_order.pop_back(); },
        "source.txt:3",
        "physical_order");
    negative(
        "B.order_duplicate",
        [](auto& f) { f.context.physical_order[1] = "L1"; },
        "source.txt:2",
        "physical_order");
    negative("B.source_missing", [](auto& f) { f.context.sources.pop_back(); }, "L3", "sources");
    negative(
        "B.source_duplicate",
        [](auto& f) { f.context.sources.push_back(f.context.sources[1]); },
        "source.txt:2",
        "sources");
    negative(
        "B.source_seal",
        [](auto& f) { f.context.sources[1].input.sha256 = std::string(64, '0'); },
        "source.txt:2",
        "sha256");
    negative(
        "B.material_unresolved",
        [](auto& f) { f.context.materials.pop_back(); },
        "source.txt:2",
        "material");
    negative(
        "B.material_duplicate",
        [](auto& f) { f.context.materials.push_back(f.context.materials[0]); },
        "materials",
        "material_id");
    negative(
        "B.case_endpoint",
        [](auto& f) {
            ec::Via v;
            v.id = "V1";
            v.start_layer = "l1";
            v.end_layer = "L3";
            f.model.vias.push_back(v);
        },
        "V1",
        "start_layer");
    negative(
        "B.enum",
        [](auto& f) { f.context.method = "CC_STRUCT_TPFA/1"; },
        "synthetic",
        "method",
        "UNSUPPORTED");
    negative(
        "B.tensor_enum",
        [](auto& f) { f.context.materials[0].kind = "Diag3"; },
        "materials",
        "kind",
        "UNSUPPORTED");
    negative(
        "B.tensor_nan",
        [](auto& f) {
            f.context.materials[0].conductivity[0] = std::numeric_limits<double>::quiet_NaN();
        },
        "materials",
        "conductivity");
    negative(
        "B.geometry_overflow",
        [](auto& f) {
            f.model.layers[1].polygons = {rect(0,
                                               0,
                                               std::numeric_limits<std::int64_t>::max(),
                                               std::numeric_limits<std::int64_t>::max())};
        },
        "source.txt:2",
        "polygons");
    negative(
        "B.geometry_zero",
        [](auto& f) { f.model.layers[1].polygons = {rect(0, 0, 0, 80)}; },
        "source.txt:2",
        "polygons");
    negative(
        "B.geometry_unsupported",
        [](auto& f) { f.model.layers[1].polygons = {{{{0, 0}, {80, 0}, {40, 80}}}}; },
        "source.txt:2",
        "polygons",
        "UNSUPPORTED");
    negative(
        "B.volume_overflow",
        [](auto& f) { f.model.dbu_m = std::numeric_limits<double>::max(); },
        "synthetic",
        "dbu_m");
    m2negative(
        "B.block_negative",
        [](auto& f) { f.context.material_blocks[0].rect_um = {160, 0, 80, 160}; },
        "rect_um");
    m2negative(
        "B.block_zero",
        [](auto& f) { f.context.material_blocks[0].rect_um = {80, 0, 80, 160}; },
        "rect_um");
    run("B.zero_power_empty", [&] {
        auto f = m2(dir);
        f.context.dies[0].power_W = 0;
        const auto p = accepted(f);
        check_m2(p, dir);
        require(p.dies == f.context.dies && f.context.refinement.empty(),
                "zero-power/empty-spots geometry lost");
    });
    run("B.utf8_case", [&] {
        auto f = fixture(dir, 2);
        f.model.layers[0].name = "层A";
        f.model.layers[1].name = "层a";
        for (std::size_t i = 0; i < 2; ++i) {
            f.context.sources[i].name = f.model.layers[i].name;
            f.context.expected_layers[i] = f.model.layers[i].name;
            f.context.physical_order[i] = f.model.layers[i].name;
        }
        f.context.dies[0].layer = "层A";
        const auto p = accepted(f);
        require(p.layers.size() == 2 && p.layers[0].source == "层A" && p.layers[1].source == "层a",
                "UTF-8/case identities merged");
    });
    auto viafixture = [&] {
        auto f = fixture(dir, 3);
        f.model.layers[0].copper = true;
        f.model.layers[0].material = "CU";
        f.model.layers[0].polygons = {rect(0, 0, 320, 240)};
        f.model.layers[1].copper = false;
        f.model.layers[1].material = "FR4";
        f.model.layers[1].polygons.clear();
        f.model.layers[2].copper = true;
        f.model.layers[2].material = "CU";
        f.model.layers[2].polygons = {rect(0, 0, 320, 240)};
        f.context.dies[0].layer = "L2";
        ec::Via v;
        v.id = "V1";
        v.start_layer = "L1";
        v.end_layer = "L3";
        v.outer_radius_dbu = 10;
        v.inner_radius_dbu = 8;
        v.dielectric_layers = {1};
        v.plating_source = "synthetic";
        v.plating_reference = "evidence.txt";
        v.plating_thickness_m = 2e-6;
        f.model.vias = {v};
        return f;
    };
    run("B.via_provenance", [&] {
        const auto f = viafixture();
        const auto p = accepted(f);
        require(p.vias.size() == 1, "lost via");
        const auto& v = p.vias[0];
        require(v.start_layer == "L1" && v.end_layer == "L3" && v.plating_source == "synthetic" &&
                    v.plating_reference == "evidence.txt" &&
                    v.dielectric_layers == std::vector<std::size_t>{1},
                "via endpoints/span/plating lost");
        bits(v.plating_thickness_m, 2e-6);
    });
    run("B.via_duplicate", [&] {
        auto f = viafixture();
        f.model.vias.push_back(f.model.vias[0]);
        rejected(f, "V1", "id");
    });
    run("B.via_span", [&] {
        auto f = viafixture();
        f.model.vias[0].dielectric_layers = {0};
        rejected(f, "V1", "dielectric_layers");
    });
    run("E.checklists", [&] {
        const auto p = accepted(fixture(dir));
        for (const std::string method : {"cc_struct_tpfa/1", "fvm_hmm_face/1"}) {
            require(std::any_of(p.requirements.begin(),
                                p.requirements.end(),
                                [&](const auto& r) {
                                    return r.method == method && r.status == "UNVERIFIED" &&
                                           !r.item.empty() && !r.source.empty() &&
                                           !r.missing.empty() && !r.responsible_role.empty();
                                }),
                    "missing sourced method checklist/owner");
        }
    });
    run("E.known_failure", [&] {
        auto f = fixture(dir);
        f.context.known_violations = {"copper connectivity violates approved gate"};
        const auto r = sl::adapt_v1(f.model, f.context);
        require(!r.projection ||
                    (!r.projection->eligible && r.projection->numerical_status == "FAIL"),
                "known violation hidden as UNVERIFIED");
        require(std::any_of(r.diagnostics.begin(),
                            r.diagnostics.end(),
                            [](const auto& d) {
                                return d.reason.find("connectivity") != std::string::npos;
                            }),
                "known violation evidence lost");
    });
    run("B.map_diagnostic", [&] {
        auto f = fixture(dir);
        f.context.material_map.file = dir / "absent.json";
        auto copy = f.model;
        std::string error;
        require(!ec::apply_material_map(copy, f.context.material_map.file, &error),
                "missing map accepted by existing API");
        const auto r = sl::adapt_v1(f.model, f.context);
        require(!r.projection && std::any_of(r.diagnostics.begin(),
                                             r.diagnostics.end(),
                                             [&](const auto& d) {
                                                 return d.reason.find(error) != std::string::npos;
                                             }),
                "existing apply_material_map diagnostic not preserved");
    });
    for (const std::string field : {"version", "source", "sha256"})
        negative(
            "E.record_missing." + field,
            [=](auto& f) {
                auto& r = *f.context.material_evidence->records[3].second;
                if (field == "version")
                    r.version.clear();
                if (field == "source")
                    r.source.clear();
                if (field == "sha256")
                    r.sha256.clear();
            },
            "material_evidence",
            "recovery." + field);
    run("E.empty_risks_allowed", [&] {
        auto f = fixture(dir);
        f.context.material_evidence->risks->clear();
        require(accepted(f).material_evidence == *f.context.material_evidence,
                "present empty risk list confused with missing field");
    });
    run("E.binary64", [&] {
        auto f = m2(dir);
        f.context.dies[0].power_W = std::nextafter(0.08, 1.0);
        f.context.dies[1].power_W = -0.0;
        const auto p = accepted(f);
        const auto bytes = sl::serialize_v1(p);
        const auto r = sl::deserialize_v1(bytes);
        require(r.projection.has_value() && r.projection->dies.size() == 2,
                "binary64 die roundtrip missing");
        for (std::size_t i = 0; i < 2; ++i)
            bits(r.projection->dies[i].power_W, f.context.dies[i].power_W);
    });
    run("B.map_duplicate", [&] {
        auto f = fixture(dir);
        f.context.material_map = {
            dir / "duplicate-map.json",
            "e30d388f4f5ad19ae77910ce391eac540a4f0a71464c37681cb6c155b1ab9cec"};
        auto copy = f.model;
        std::string error;
        require(!ec::apply_material_map(copy, f.context.material_map.file, &error),
                "existing mapper accepted duplicate keys");
        const auto r = sl::adapt_v1(f.model, f.context);
        require(!r.projection && std::any_of(r.diagnostics.begin(),
                                             r.diagnostics.end(),
                                             [&](const auto& d) {
                                                 return d.reason.find(error) != std::string::npos;
                                             }),
                "duplicate-key mapping diagnostic lost");
    });
    run("X.via_permutation", [&] {
        auto f = viafixture();
        const auto before = sl::serialize_v1(accepted(f));
        std::reverse(f.model.layers.begin(), f.model.layers.end());
        require(sl::serialize_v1(accepted(f)) == before,
                "via storage order changed canonical projection");
    });
    for (const std::string corruption : {"truncated", "checksum", "trailing", "version"})
        run("X.archive." + corruption, [&] {
            auto bytes = sl::serialize_v1(accepted(m2(dir)));
            if (corruption == "truncated")
                bytes.resize(bytes.size() / 2);
            if (corruption == "checksum")
                bytes.back() ^= 1;
            if (corruption == "trailing")
                bytes += "extra";
            if (corruption == "version")
                bytes[0] = 'X';
            const auto r = sl::deserialize_v1(bytes);
            require(!r.projection && !r.diagnostics.empty(), "damaged archive accepted");
        });
    run("X.die_overlap", [&] {
        auto f = m2(dir);
        f.context.dies[1].rect_um = f.context.dies[0].rect_um;
        rejected(f, "D2", "rect_um");
    });
    negative("X.axis_order", [](auto& f) { f.context.x_um[1] = 0; }, "synthetic", "x_um");
    negative("X.axis_boundary", [](auto& f) { f.context.y_um.back() = 320; }, "synthetic", "dbu_m");
    if (expected.empty() || executed != expected) {
        ++failed;
        for (const auto& id : expected)
            if (!executed.contains(id))
                std::cerr << "NOT_EXECUTED " << id << '\n';
        for (const auto& id : executed)
            if (!expected.contains(id))
                std::cerr << "UNMANIFESTED " << id << '\n';
    }
    struct rusage usage{};
    const int rss_status = getrusage(RUSAGE_SELF, &usage);
    const double wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::ofstream metrics(output / "screen-import-metrics.json");
    metrics << "{\"executed\":" << executed.size() << ",\"expected\":" << expected.size()
            << ",\"failed\":" << failed << ",\"wall_s\":" << wall << ",\"input_cases\":" << scale
            << ",\"process_peak_rss_bytes\":";
    if (rss_status == 0)
        metrics << static_cast<long long>(usage.ru_maxrss) * 1024LL;
    else
        metrics << "null";
    metrics << ",\"exchange_bytes\":0,\"scope\":\"synthetic in-process only; no product compliance "
               "claim\"}\n";
    std::cout << "executed=" << executed.size() << " expected=" << expected.size()
              << " failed=" << failed << " wall_s=" << wall << " peak_rss_KiB=" << usage.ru_maxrss
              << " exchange_bytes=0\n";
    return failed == 0 ? 0 : 1;
}
