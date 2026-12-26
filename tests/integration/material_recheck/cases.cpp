#include "recheck.hpp"

#include <Kokkos_Core.hpp>
#include <chipcae/jobmgr/local_paths.hpp>
#include <chipcae/material/screen_diag3/v1.hpp>
#include <chipcae/solvers/struct_thermal/trace_adapter.hpp>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace ec = chipcae::geometry::ecad;
namespace sl = ec::screen_layers;
using namespace material_recheck;
void require(bool ok, const std::string& why) {
    if (!ok)
        throw std::runtime_error(why);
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

J independent(const Request& q) {
    auto m = tr::map_traces(
        q.stack, q.poly, q.columns, q.conductivity, q.grid, tr::Kind::diag3, q.raw_layout);
    require(bool(m), "independent map_traces");
    auto c = q.context;
    for (auto& [name, e] : c.material_evidence->records)
        if (name == "equivalent" && e)
            e->source = q.after_source;
    auto a = sl::adapt_v1(q.model, c);
    require(bool(a.projection), "independent adapt_v1");
    auto p = th::mapped_problem(m.value());
    require(bool(p), "independent mapped_problem");
    p.value().sources = q.sources;
    p.value().bottom_K = q.bottom_K;
    p.value().ambient_K = q.ambient_K;
    p.value().h = q.h;
    J faces = J::array();
    th::Options opts;
    opts.face = [&](const th::Face& f) {
        J v = J::array();
        v.push_back(f.cell);
        v.push_back(f.axis);
        v.push_back(f.side);
        v.push_back(f.rise);
        v.push_back(f.out_W);
        v.push_back(f.neighbor_out_W);
        faces.push_back(v);
    };
    auto solved = th::solve(p.value(), opts);
    require(bool(solved), "independent solve/audit");
    J field = J::object();
    field["rise"] = solved.value().rise;
    field["reference_K"] = solved.value().reference_K;
    J result = J::object();
    result["field"] = field;
    result["faces"] = faces;
    result["cell_W"] = solved.value().balance.cell_W;
    result["residual"] = solved.value().true_relative_residual;
    J projection = J::object();
    projection["mapping"] = m.value().signature;
    projection["adapted_sha256"] = chipcae::jobmgr::sha256_hex(sl::serialize_v1(*a.projection));
    J r = J::object();
    r["projection"] = projection;
    r["field"] = field;
    r["result"] = result;
    return r;
}
std::string own_hash(const J& v) {
    return chipcae::jobmgr::sha256_hex(v.to_string());
}
void independent_evidence(const J& r, const Request& q) {
    auto expected = independent(q);
    require(r.at("projection_evidence").at("input_binding_sha256") ==
                r.at("recheck_evidence").at("projection").at("input_binding_sha256"),
            "projection input association");
    require(r.at("recovery_evidence").at("upstream_result_sha256") ==
                r.at("recheck_evidence").at("projection").at("result_sha256"),
            "recovery upstream association");

    for (const char* key : {"projection", "field", "result"})
        require(r.at(key) == expected.at(key), "independent output mismatch");
    for (const auto& stage : {std::string("projection"), std::string("recovery")}) {
        auto e = r.at(stage + "_evidence");
        auto key = stage == "projection" ? "projection" : "result";
        require(e.at("output_sha256").as<std::string>() == own_hash(expected.at(key)),
                "independent output digest");
        require(own_hash(e) ==
                    r.at("recheck_evidence").at(stage).at("result_sha256").as<std::string>(),
                "independent associated digest");
    }
    require(r.at("recheck_evidence").at("recovery").at("field_sha256").as<std::string>() ==
                own_hash(expected.at("field")),
            "independent field digest");
}
void verify(const J& r) {
    require(r.at("projection_rechecked").as<bool>() && r.at("recovery_rechecked").as<bool>(),
            r.at("reason").as<std::string>());
    const auto& e = r.at("evidence");
    require(e.at("after") == r.at("after"), "after association");
    require(digest(e) == r.at("evidence_sha256").as<std::string>(), "evidence digest");
    require(digest(r.at("projection")) == e.at("projection_sha256").as<std::string>(),
            "projection digest");
    require(digest(r.at("field")) == e.at("field_sha256").as<std::string>(), "field digest");
    require(digest(r.at("result")) == e.at("result_hash").as<std::string>(), "result digest");
    require(r.at("field").at("rise").size() == 24, "actual cell count");
    for (const auto& v : r.at("field").at("rise").array_range())
        require(v.as<double>() == 0, "independent zero-power exact field");
    for (const auto& v : r.at("result").at("cell_W").array_range())
        require(v.as<double>() == 0, "zero-power balance");
    auto tampered = e;
    tampered["version"] = "wrong";
    require(digest(tampered) != digest(e), "version association");
}
int main(int argc, char** argv) {
    Kokkos::ScopeGuard guard(argc, argv);
    try {
        require(argc == 3, "arguments");
        std::string name = argv[1];
        std::filesystem::path dir = argv[2];
        std::filesystem::create_directories(dir);
        for (const auto& f : std::filesystem::directory_iterator(FIXTURES))
            if (f.is_regular_file())
                std::filesystem::copy_file(f.path(),
                                           dir / f.path().filename(),
                                           std::filesystem::copy_options::overwrite_existing);
        std::filesystem::copy_file(dir / "equivalent-evidence.txt",
                                   dir / "other-supplier.txt",
                                   std::filesystem::copy_options::overwrite_existing);
        auto f = fixture(dir, 2);
        Request q;
        q.model = f.model;
        q.context = f.context;
        q.after_source = "equivalent-evidence.txt";
        q.after_version = "revision-2";
        const th::Problem defaults;
        q.bottom_K = defaults.bottom_K;
        q.ambient_K = defaults.ambient_K;
        q.h = defaults.h;
        q.poly.dbu_m = 1e-6;
        for (auto x : f.context.x_um)
            q.grid.x.push_back(static_cast<double>(x) * 1e-6);
        for (auto y : f.context.y_um)
            q.grid.y.push_back(static_cast<double>(y) * 1e-6);
        q.grid.z.push_back(0);
        std::ifstream raw(dir / "source.txt");
        q.raw_layout.assign(std::istreambuf_iterator<char>(raw), {});
        for (const auto& m : f.context.materials)
            q.conductivity.emplace(m.id, m.conductivity[0]);
        for (const auto& layer : f.model.layers) {
            auto& l = q.stack.layers.emplace_back();
            l.name = layer.name;
            l.thickness = layer.thickness_m;
            l.material = "fr4_eq";
            q.grid.z.push_back(q.grid.z.back() + layer.thickness_m);
        }
        // Preserve the existing fixture's zero-power die and its physical support.
        for (const auto& die : f.context.dies) {
            th::Source source{{die.rect_um[0] * 1e-6, die.rect_um[1] * 1e-6, 0},
                              {die.rect_um[2] * 1e-6, die.rect_um[3] * 1e-6, q.grid.z[1]},
                              die.power_W};
            q.sources.push_back(source);
        }
        if (name == "A5.M3_legacy_two_arg_unrechecked") {
            namespace leaf = chipcae::material::screen_diag3::v1;
            q.after_source = "other-supplier.txt";
            auto real = recheck(q);
            verify(real);
            auto legacy = leaf::evaluate(real.at("pair"), {});
            require(legacy.at("status").as<std::string>() == "PASS", "legacy input invalid");
            require(legacy.at("projection_invalidated").as<bool>(), "fixture did not invalidate");
            require(!legacy.at("projection_rechecked").as<bool>(),
                    "legacy projection_rechecked expected false; got true");
            require(!legacy.at("recovery_rechecked").as<bool>(), "legacy recovery rechecked");
            // Observation of current behaviour, NOT a contract: the legacy provenance_pair
            // branch emits no reason field today. Rejection is established by the three
            // flags above. If the leaf later emits a rejection reason, update this check;
            // it must not be used to block the producer from doing so.
            require(!legacy.contains("reason"), "legacy unexpectedly emitted reason");
            std::cout << "PASS " << name << " projection_rechecked=false; reason absent\n";
            return 0;
        }
        if (name == "A5.M3_recheck_failure") {
            q.grid.x = {0, 0};
            auto r = recheck(q);
            require(!r.at("projection_rechecked").as<bool>() &&
                        !r.at("recovery_rechecked").as<bool>(),
                    "failed producer reported success");
            require(r.at("reason").as<std::string>().find("map_traces") != std::string::npos,
                    "producer failure stage");
            require(!r.contains("evidence"), "failure published evidence");
            std::cout << "PASS " << name << " " << r.at("reason") << '\n';
            return 0;
        }
        if (name == "A5.M3_fixed_digest_rejected") {
            namespace leaf = chipcae::material::screen_diag3::v1;
            auto real = recheck(q);
            verify(real);
            independent_evidence(real, q);
            auto fixed = [](const leaf::RecheckRequest& r) -> std::optional<leaf::RecheckEvidence> {
                return leaf::RecheckEvidence{"fixed-no-computation",
                                             r.after_binding_sha256,
                                             std::string(64, 'c'),
                                             r.stage == "recovery" ? std::string(64, 'd') : ""};
            };
            auto fake = leaf::evaluate(real.at("pair"), {}, leaf::RecheckServices{fixed, fixed});
            require(fake.at("recheck_evidence").at("projection").at("result_sha256") !=
                        real.at("recheck_evidence").at("projection").at("result_sha256"),
                    "fixed digest escaped independent check");
            auto candidate = real;
            candidate["recheck_evidence"] = fake.at("recheck_evidence");
            bool caught = false;
            try {
                independent_evidence(candidate, q);
            } catch (const std::exception&) {
                caught = true;
            }
            require(caught, "fixed callback passed independent verifier");
            std::cout << "PASS " << name
                      << " fixed callback caught by independent real producer digest comparison\n";
            return 0;
        }
        auto first = recheck(q);
        verify(first);
        independent_evidence(first, q);
        if (name != "A5.M3_same_source_no_invalidate")
            q.after_source = "other-supplier.txt";
        auto r = recheck(q);
        verify(r);
        independent_evidence(r, q);
        bool changed = name != "A5.M3_same_source_no_invalidate";
        require(r.at("projection_invalidated").as<bool>() == changed, "invalidation");
        require(r.at("recovery_invalidated").as<bool>() == changed, "recovery invalidation");
        require(r.at("old_dependency_reusable").as<bool>() == !changed, "reuse");
        require(r.at("before").at("physics_hash") == r.at("after").at("physics_hash"),
                "physics changed");
        for (const char* key : {"input_hash", "preview_sha256", "command_hash", "model_hash"})
            require((r.at("before").at(key) != r.at("after").at(key)) == changed, "binding change");
        if (changed) {
            require(first.at("evidence_sha256") != r.at("evidence_sha256"), "old evidence reused");
            for (const char* stage : {"projection", "recovery"})
                require(first.at("recheck_evidence").at(stage).at("result_sha256") !=
                            r.at("recheck_evidence").at(stage).at("result_sha256"),
                        "old stage evidence reused");
        }
        std::cout << "PASS " << name
                  << " map_traces -> adapt_v1 -> solve/audit cells=24 exact zero-power field and "
                     "balance; evidence="
                  << r.at("evidence_sha256") << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << argv[1] << ": " << e.what() << '\n';
        return 1;
    }
}
