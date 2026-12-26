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

void require_reversed_rejection(const J& r, const std::string& name) {
    bool rejected = false;
    try {
        require(r.at("projection_rechecked").as<bool>() && r.at("recovery_rechecked").as<bool>(),
                "reversed acceptance: " + name);
    } catch (const std::runtime_error& e) {
        rejected = true;
        std::cout << "EXPECTED ASSERTION FAILURE " << e.what() << '\n';
    }
    require(rejected, "reversed assertion unexpectedly accepted " + name);
}

std::size_t sealed_cells(const char* key) {
    std::ifstream input(std::filesystem::path(__FILE__).parent_path() / "sealed-service.json");
    require(bool(input), "sealed service output missing");
    auto sealed = J::parse(input);
    return std::string(key) == "projection"
               ? sealed.at("projection").at("adapted_cells").as<std::size_t>()
               : sealed.at("field").at("rise").size();
}

void require_fixture_cells(std::size_t derived, std::size_t actual, const char* key) {
    const auto sealed = sealed_cells(key);
    require(derived == sealed, std::string(key) + " fixture/sealed cell count");
    require(derived == actual, std::string(key) + " fixture/actual cell count");
    require(sealed == actual, std::string(key) + " sealed/actual cell count");
    std::cout << "CELL COUNTS " << key << " fixture=" << derived << " sealed=" << sealed
              << " actual=" << actual << '\n';
}

void require_reversed_cell_rejection(std::size_t derived, std::size_t actual, const char* key) {
    bool rejected = false;
    try {
        require_fixture_cells(derived + 1, actual, key);
    } catch (const std::runtime_error& e) {
        rejected = true;
        std::cout << "EXPECTED ASSERTION FAILURE fixture+1 " << e.what() << '\n';
    }
    require(rejected, std::string(key) + " fixture+1 unexpectedly accepted");
}

// Unique Cartesian faces, including both boundaries; input grid only.
std::size_t fixture_faces(const Request& q) {
    const auto nx = q.grid.x.size() - 1;
    const auto ny = q.grid.y.size() - 1;
    const auto nz = q.grid.z.size() - 1;
    return (nx + 1) * ny * nz + nx * (ny + 1) * nz + nx * ny * (nz + 1);
}

void require_fixture_faces(std::size_t derived, std::size_t actual) {
    require(derived == actual, "fixture/actual face count");
    std::cout << "FACE COUNTS fixture=" << derived << " actual=" << actual << '\n';
}

void require_reversed_face_rejection(std::size_t derived, std::size_t actual) {
    bool rejected = false;
    try {
        require_fixture_faces(derived + 1, actual);
    } catch (const std::runtime_error& e) {
        rejected = true;
        std::cout << "EXPECTED ASSERTION FAILURE faces fixture+1 " << e.what() << '\n';
    }
    require(rejected, "faces fixture+1 unexpectedly accepted");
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
    require((a.projection->x_m.size() - 1) * (a.projection->y_m.size() - 1) *
                    (a.projection->z_m.size() - 1) ==
                sealed_cells("projection"),
            "adapted fixture cells");
    require_fixture_cells(fixture_cells(q, true),
                          (a.projection->x_m.size() - 1) * (a.projection->y_m.size() - 1) *
                              (a.projection->z_m.size() - 1),
                          "projection");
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
    require_fixture_faces(fixture_faces(q), faces.size());
    require_reversed_face_rejection(fixture_faces(q), faces.size());
    J field = J::object();
    field["rise"] = solved.value().rise;
    field["reference_K"] = solved.value().reference_K;
    J result = J::object();
    result["field"] = field;
    result["faces"] = faces;
    result["cell_W"] = solved.value().balance.cell_W;
    result["residual"] = solved.value().true_relative_residual;
    J projection = J::object();
    projection["adapted_cells"] = (a.projection->x_m.size() - 1) * (a.projection->y_m.size() - 1) *
                                  (a.projection->z_m.size() - 1);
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
void verify(const J& r, const Request& q) {
    require(r.at("projection_rechecked").as<bool>() && r.at("recovery_rechecked").as<bool>(),
            r.at("reason").as<std::string>());
    const auto& e = r.at("evidence");
    require(e.at("after") == r.at("after"), "after association");
    require(digest(e) == r.at("evidence_sha256").as<std::string>(), "evidence digest");
    require(digest(r.at("projection")) == e.at("projection_sha256").as<std::string>(),
            "projection digest");
    require(digest(r.at("field")) == e.at("field_sha256").as<std::string>(), "field digest");
    require(digest(r.at("result")) == e.at("result_hash").as<std::string>(), "result digest");
    require(r.at("projection").at("adapted_cells").as<std::size_t>() == sealed_cells("projection"),
            "service adapt_v1 cell count");
    require(r.at("field").at("rise").size() == sealed_cells("field"), "actual cell count");
    require_fixture_faces(fixture_faces(q), r.at("result").at("faces").size());
    require_reversed_face_rejection(fixture_faces(q), r.at("result").at("faces").size());
    const auto projection = r.at("projection").at("adapted_cells").as<std::size_t>();
    const auto field = r.at("field").at("rise").size();
    require_fixture_cells(fixture_cells(q, true), projection, "projection");
    require_fixture_cells(fixture_cells(q, false), field, "field");
    require_reversed_cell_rejection(fixture_cells(q, true), projection, "projection");
    require_reversed_cell_rejection(fixture_cells(q, false), field, "field");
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
        auto q = fixture_request(dir);
        if (name == "dump-service") {
            std::cout << recheck(q);
            return 0;
        }
        if (name == "dump-model") {
            std::cout << model_input(q);
            return 0;
        }
        if (name == "A5.M3_legacy_two_arg_unrechecked") {
            namespace leaf = chipcae::material::screen_diag3::v1;
            q.after_source = "other-supplier.txt";
            auto real = recheck(q);
            verify(real, q);
            auto legacy = leaf::evaluate(real.at("pair"), {});
            require(legacy.at("status").as<std::string>() == "PASS", "legacy input invalid");
            require(legacy.at("projection_invalidated").as<bool>(), "fixture did not invalidate");
            require(!legacy.at("projection_rechecked").as<bool>(),
                    "legacy projection_rechecked expected false; got true");
            require(!legacy.at("recovery_rechecked").as<bool>(), "legacy recovery rechecked");
            require_reversed_rejection(legacy, name);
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
            require_reversed_rejection(r, name);
            std::cout << "PASS " << name << " " << r.at("reason") << '\n';
            return 0;
        }
        if (name == "A5.M3_fixed_digest_rejected") {
            namespace leaf = chipcae::material::screen_diag3::v1;
            auto real = recheck(q);
            verify(real, q);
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
        if (name == "A5.M3_missing_model" || name == "A5.M3_other_model" ||
            name == "A5.M3_stale_binding" || name == "A5.M3_old_dependency") {
            namespace leaf = chipcae::material::screen_diag3::v1;
            if (name == "A5.M3_old_dependency")
                q.after_source = "other-supplier.txt";
            auto real = recheck(q);
            verify(real, q);
            auto pair = real.at("pair");
            if (name == "A5.M3_other_model") {
                auto other = q;
                other.model.id = "previous-model";
                auto sealed = recheck(other);
                verify(sealed, other);
                require(sealed.at("pair").at("model") != real.at("pair").at("model"),
                        "replay fixture models must differ");
                auto replay =
                    [sealed](
                        const leaf::RecheckRequest& req) -> std::optional<leaf::RecheckEvidence> {
                    const auto& e = sealed.at("recheck_evidence").at(req.stage);
                    return leaf::RecheckEvidence{e.at("producer").as<std::string>(),
                                                 e.at("input_binding_sha256").as<std::string>(),
                                                 e.at("result_sha256").as<std::string>(),
                                                 e.at("field_sha256").as<std::string>()};
                };
                auto r = leaf::evaluate(pair, {}, leaf::RecheckServices{replay, replay});
                require(!r.at("projection_rechecked").as<bool>() &&
                            !r.at("recovery_rechecked").as<bool>(),
                        "other model replay accepted");
                require(r.at("reason").as<std::string>() == "未核: stale input binding",
                        "unexpected replay rejection reason");
                require_reversed_rejection(r, "sealed other model replay");
                std::cout << "sealed other model replay rejected: " << r.at("reason") << '\n';
            }

            auto services = services_for(q);
            if (name == "A5.M3_missing_model")
                pair.erase("model");
            if (name == "A5.M3_other_model")
                pair["model"]["id"] = "another-model";
            if (name == "A5.M3_stale_binding" || name == "A5.M3_old_dependency") {
                auto cb =
                    [name, pair](
                        const leaf::RecheckRequest& req) -> std::optional<leaf::RecheckEvidence> {
                    return leaf::RecheckEvidence{
                        "negative",
                        name == "A5.M3_stale_binding" ? std::string(64, '0')
                                                      : req.after_binding_sha256,
                        pair.at("before")
                            .at("material_evidence")
                            .at(req.stage)
                            .at("sha256")
                            .as<std::string>(),
                        req.stage == "recovery" ? std::string(64, 'd') : ""};
                };
                services = {cb, cb};
            }
            auto r = leaf::evaluate(pair, {}, services);
            require(!r.at("projection_rechecked").as<bool>() &&
                        !r.at("recovery_rechecked").as<bool>(),
                    "negative accepted");
            if (name == "A5.M3_old_dependency") {
                require(r.at("projection_invalidated").as<bool>(),
                        "old dependency fixture not invalidated");
                require(r.at("reason").as<std::string>() == "未核: old dependency reused",
                        "wrong old dependency rejection gate");
                auto unchanged = pair;
                unchanged["after_source"] =
                    pair.at("before").at("material_evidence").at("equivalent").at("source");
                auto control = leaf::evaluate(unchanged, {}, services);
                require(!control.at("projection_invalidated").as<bool>(),
                        "control still invalidated");
                require(!control.contains("reason") ||
                            control.at("reason").as<std::string>() != "未核: old dependency reused",
                        "old dependency gate fired without invalidation");
                require(control.at("projection_rechecked").as<bool>() &&
                            control.at("recovery_rechecked").as<bool>(),
                        "complete control rejected");
                std::cout << "old dependency gate evaluate.cpp:572 invalidated=true reason="
                          << r.at("reason") << "; control invalidated=false rechecked=true\n";
            }
            bool reversed_failed = false;
            try {
                require(r.at("recovery_rechecked").as<bool>(), "reversed assertion");
            } catch (const std::exception&) {
                reversed_failed = true;
            }
            require(reversed_failed, "reversal failed to detect rejection");
            std::cout << "PASS " << name << " " << r.at("reason") << '\n';
            return 0;
        }
        if (name == "A5.M3_same_source_reuses_sealed" ||
            name == "A5.M3_changed_source_recomputes") {
            SourceSession session(q);
            auto first = session.run(q.after_source);
            verify(first, q);
            independent_evidence(first, q);
            require(session.service_calls() == 1, "initial service call");
            const auto original_bytes = first.to_string();
            const auto calls_before = session.service_calls();
            const bool changed = name == "A5.M3_changed_source_recomputes";
            if (changed)
                q.after_source = "other-supplier.txt";
            // Mutating a caller's copy must not mutate the stored seal.
            first["reason"] = "caller mutation";
            auto result = session.run(q.after_source);
            auto calls = session.service_calls() - calls_before;
            require(calls == (changed ? 1u : 0u), "source edit service call count");
            verify(result, q);
            independent_evidence(result, q);
            if (!changed) {
                require(result.to_string() == original_bytes, "sealed bytes changed on reuse");
            } else {
                require(result.to_string() != original_bytes, "source change reused sealed bytes");
                require(result.at("projection_invalidated").as<bool>() &&
                            result.at("recovery_invalidated").as<bool>(),
                        "source change invalidation");
                require(!result.at("old_dependency_reusable").as<bool>(), "source change reusable");
            }
            std::cout << "PASS " << name << " auxiliary_test_cache_calls=" << calls
                      << " sealed_bytes_equal=" << (result.to_string() == original_bytes)
                      << " bytes=" << result.to_string().size() << '\n';
            return 0;
        }
        if (name == "A5.M3_same_source_no_invalidate") {
            namespace leaf = chipcae::material::screen_diag3::v1;
            auto baseline = recheck(q);
            auto real_services = services_for(q);
            std::size_t calls = 0;
            auto observed = [&](const leaf::RecheckRequest& req) {
                ++calls;
                auto out = req.stage == "projection" ? real_services.projection(req)
                                                     : real_services.recovery(req);
                require(out.has_value(), "real service failed");
                std::cout << "REAL SERVICE completed stage=" << req.stage
                          << " binding=" << req.after_binding_sha256 << '\n';
                return out;
            };
            for (int run = 0; run != 2; ++run) {
                const auto before = calls;
                auto result = leaf::evaluate(baseline.at("pair"), {}, {observed, observed});
                require(!result.at("projection_invalidated").as<bool>(), "same source invalidated");
                require(result.at("projection_rechecked").as<bool>() &&
                            result.at("recovery_rechecked").as<bool>(),
                        "real service not rechecked");
                require(calls - before == 2, "real service invocation delta");
                std::cout << "NO TEST CACHE run=" << run << " before=" << before
                          << " after=" << calls << " delta=" << calls - before
                          << " production non-recomputation UNPROVEN\n";
            }
        }
        SourceSession session(q);
        auto first = session.run(q.after_source);
        verify(first, q);
        independent_evidence(first, q);
        if (name != "A5.M3_same_source_no_invalidate")
            q.after_source = "other-supplier.txt";
        auto r = session.run(q.after_source);
        verify(r, q);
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
        std::cout << "PASS " << name << " map_traces -> adapt_v1 -> solve/audit cells="
                  << r.at("projection").at("adapted_cells")
                  << " field_cells=" << r.at("field").at("rise").size()
                  << " exact zero-power field and "
                     "balance; evidence="
                  << r.at("evidence_sha256") << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << argv[1] << ": " << e.what() << '\n';
        return 1;
    }
}
