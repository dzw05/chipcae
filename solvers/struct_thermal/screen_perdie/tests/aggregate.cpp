#include "../fixtures/fields.hpp"

#include <Kokkos_Core.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace acceptance;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

void near(double actual, double expected, const std::string& what) {
    // Functional assertions on synthetic data only, never an engineering gate.
    require(std::isfinite(actual) && std::abs(actual - expected) <= 1e-10, what);
}

void error_is(const Error& error, std::string_view code) {
    require(error.code == code && !error.reason.empty() && !error.field.empty(),
            "expected " + std::string(code) + " with field and reason, got '" + error.code + "'");
}

void verify_index(const Field& f) {
    require(f.temperature_kind == "absolute_K", "adapter did not produce absolute_K");
    require(f.temperature.size() == 24 && f.part_off.size() == 25, "incomplete 2x3x4 field");
    for (const auto [i, j, k, p, c] : indices) {
        const std::string where = "prototype " + std::to_string(p) + " -> CV " + std::to_string(c);
        near(f.temperature.at(c), 308.40 + static_cast<double>(p), where + " rise + reference");
        near(f.source_W.at(c), static_cast<double>(p + 1), where + " injection");
        require(f.region.at(c) == (i == 0 ? 7u : 8u), where + " region");
        require(f.part_off.at(c) == c && f.part_off.at(c + 1) == c + 1 && f.part.at(c) == p &&
                    f.parts.at(p).cv_id == c && f.parts.at(p).elem_gid == 100 + p,
                where + " part bijection");
        const XYZ lo{x_m.at(i), y_m.at(j), z_m.at(k)},
            hi{x_m.at(i + 1), y_m.at(j + 1), z_m.at(k + 1)};
        for (Id d = 0; d < 3; ++d)
            near(f.centroid_m.at(c)[d] * 1e6, (lo[d] + hi[d]) * 5e5, where + " centroid (um)");
        near(f.volume_m3.at(c) * 1e15,
             (hi[0] - lo[0]) * (hi[1] - lo[1]) * (hi[2] - lo[2]) * 1e15,
             where + " volume (1000 um^3)");
    }
}

void index_adapter() {
    const auto result = normalize(nonsquare());
    require(result.field.has_value(), "expected all 24 prototype CVs in contract order");
    verify_index(*result.field);
}

void check_deltas(bool position_only) {
    auto a = grid({0, 1, 2});
    a.sources[0].active = {{"S1", {0, 0, 1, 1}, 1}};
    a.source_W = {1, 0};
    a.temperature = {320, 310};
    auto b = a;
    if (position_only) {
        // Refine y only. The unique peak crosses exactly one unchanged x face.
        b = grid({0, 1, 2}, {0, 0.5, 1});
        b.sources = a.sources;
        b.source_W = {0.5, 0, 0.5, 0};
        b.temperature = {318, 320, 318, 310};
    } else {
        b.sources[0].active[0].rect_um = {1, 0, 2, 1};
        b.source_W = {0, 1};
        b.temperature = {315, 325};
    }
    const auto d = diagnose_supplied_snapshots(a, b);
    require(d.has_value(),
            position_only ? "expected a resolution diagnostic for a one-cell shift"
                          : "expected both old-point and new-peak deltas");
    require(d->additional_solves == 0, "diagnostics triggered a solve");
    require(d->status == "UNVERIFIED", "unsigned diagnostic promoted to numerical evidence");
    near(d->peak_delta_K, position_only ? 0 : 5, "peak delta");
    near(d->old_point_delta_K.value(), position_only ? -2 : -5, "old point delta");
    if (position_only)
        require(d->position_risk.value() && !d->temperature_risk, "lost position-only risk");
}

class Suite {
    std::filesystem::path output;
    Id failures = 0;

public:
    explicit Suite(const char* path) : output(path) {}

    template <class Test>
    void run(const std::string& name, Test test) {
        try {
            test();
            std::cout << "OK " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cout << "FAIL " << name << " " << e.what() << '\n';
        }
    }

    template <class Mutate>
    void reject(const std::string& name, Mutate mutate) {
        run(name, [&] {
            auto f = weighted();
            mutate(f);
            auto err = validate(f);
            require(err.has_value(), "expected explicit rejection, got no error");
            error_is(*err, "INPUT_INVALID");
        });
    }

    void report(const std::string& name,
                const Field& field,
                Id chunk = 2,
                const std::vector<Request>& requests = {}) {
        run(name, [&] {
            std::ofstream out;
            out.exceptions(std::ios::failbit | std::ios::badbit);
            out.open(output / (name + ".json"), std::ios::binary);
            summarize_dies(field, chunk, requests, out);
            out.close();
        });
    }

    void history() {
        run("history", [&] {
            Key key{"old", "D1", "design", {0.5, 0.5, 0.5}, "Si-A"};
            const Saved saved{key, 0, {1}, 60.63768216846236, 25.637682168462362};
            std::vector<Request> requests{{key, "saved"}};
            key.xyz_um[0] = 1.5;
            requests.push_back({key, "unstored"});
            key = saved.key;
            key.result = "another";
            requests.push_back({key, "other-result"});
            std::ofstream out;
            out.exceptions(std::ios::failbit | std::ios::badbit);
            out.open(output / "history.json", std::ios::binary);
            checked(lookup_saved_points(std::span(&saved, 1), requests, out));
            out.close();
        });
    }

    int status() const { return failures ? 1 : 0; }
};

void invalid_fields(Suite& s) {
    s.run("valid-field",
          [] { require(!validate(weighted()), "rejected the unmodified positive control"); });
    s.reject("empty-dies", [](Field& f) {
        f.sources.clear();
        f.bindings[0].die.reset();
    });
    s.reject("missing-layer", [](Field& f) { f.bindings[0].layer.clear(); });
    s.reject("missing-material", [](Field& f) { f.bindings[0].material.clear(); });
    s.reject("missing-side", [](Field& f) { f.bindings[0].side.clear(); });
    s.reject("duplicate-die", [](Field& f) { f.sources.push_back(f.sources[0]); });
    s.reject("duplicate-support", [](Field& f) { f.parts[1].elem_gid = f.parts[0].elem_gid; });
    s.reject("duplicate-region", [](Field& f) { f.bindings.push_back(f.bindings[0]); });
    s.reject("missing-support", [](Field& f) { f.bindings[0].parts.pop_back(); });
    s.reject("wrong-region", [](Field& f) { f.parts[0].region = 8; });
    s.reject("cross-boundary", [](Field& f) { f.bindings[0].hi_m[0] = 3e-6; });
    s.reject("cross-region-cv", [](Field& f) {
        f = multipart();
        f.parts[2].region = 8;
        f.bindings[0].parts = {0, 1};
        f.bindings[0].hi_m = f.parts[1].hi_m;
        f.bindings.push_back(
            {8, std::nullopt, "L1", "M3", "other", {2}, f.parts[2].lo_m, f.parts[2].hi_m});
    });
    s.reject("bad-cv", [](Field& f) { f.parts[0].cv_id = 2; });
    s.reject("wrong-inverse", [](Field& f) { f.part = {1, 0}; });
    s.reject("bad-offset", [](Field& f) { f.part_off.back() = 3; });
    s.reject("truncated-field", [](Field& f) { f.temperature.pop_back(); });
    s.reject("truncated-source", [](Field& f) { f.source_W.pop_back(); });
    s.reject("nonmonotone-axis", [](Field& f) { f.x_m[1] = 0; });
    s.reject("nan-temperature",
             [](Field& f) { f.temperature[0] = std::numeric_limits<double>::quiet_NaN(); });
    s.reject("infinite-power",
             [](Field& f) { f.source_W[0] = std::numeric_limits<double>::infinity(); });
    s.reject("zero-volume", [](Field& f) { f.volume_m3[0] = 0; });
    s.reject("negative-volume", [](Field& f) { f.volume_m3[0] = -1e-18; });
    s.reject("dimension-overflow",
             [](Field& f) { f.shape = {std::numeric_limits<Id>::max() / 2 + 2, 2, 1}; });
    s.reject("sum-overflow",
             [](Field& f) { f.source_W.assign(2, std::numeric_limits<double>::max()); });
    s.reject("unpermuted", [](Field& f) {
        f = nonsquare().arrays;
        f.temperature_kind = "absolute_K";
        for (auto& t : f.temperature)
            t += 308.15;
    });
}

void additional_cases(Suite& s, const std::filesystem::path& output) {
    s.reject("wrong-kind", [](Field& f) { f.temperature_kind = "absolute_C"; });
    s.reject("negative-absolute", [](Field& f) { f.temperature.front() = -1; });
    s.reject("nonfinite-centroid",
             [](Field& f) { f.centroid_m[0][0] = std::numeric_limits<double>::quiet_NaN(); });
    s.reject("wrong-volume", [](Field& f) { f.volume_m3[0] *= 2; });
    s.reject("wrong-centroid", [](Field& f) { f.centroid_m[0][0] *= 1.5; });
    s.reject("off-axis", [](Field& f) { f.parts.front().hi_m[0] *= 0.5; });
    s.reject("duplicate-side", [](Field& f) {
        f = ownership();
        f.bindings[2].side = f.bindings[1].side;
    });
    s.reject("duplicate-spot",
             [](Field& f) { f.sources[0].active.push_back(f.sources[0].active.front()); });
    s.reject("spot-outside", [](Field& f) { f.sources[0].active.front().rect_um[2] = 5; });
    s.reject("spot-inf", [](Field& f) {
        f.sources[0].active.front().rect_um[2] = std::numeric_limits<double>::infinity();
    });
    s.reject("negative-injection", [](Field& f) { f.source_W[1] = -1; });
    s.reject("invalid-utf8", [](Field& f) { f.bindings.front().material = "\xED\xA0\x80"; });
    s.reject("invalid-subcell", [](Field& f) { f.parts.front().subcell = 1; });
    s.reject("missing-input", [](Field& f) { f.sources.clear(); });
    s.reject("bad-csr-row", [](Field& f) {
        f = multipart();
        f.part = {2, 0, 1};
    });
    s.reject("wrong-layout-tag", [](Field& f) { f.method = "cc_struct_tpfa/2"; });
    s.run("overflow-reference", [] {
        auto p = nonsquare();
        p.reference_K = std::numeric_limits<double>::max();
        p.arrays.temperature[0] = *p.reference_K;
        auto n = normalize(p);
        require(!n.field, "accepted overflowing reference");
        error_is(n.error, "INPUT_INVALID");
    });
    s.run("double-normalization", [] {
        auto p = nonsquare();
        p.arrays.temperature_kind = "absolute_K";
        auto n = normalize(p);
        require(!n.field, "added reference to absolute K");
        error_is(n.error, "INPUT_INVALID");
    });
    s.run("bad-prototype", [] {
        auto p = nonsquare();
        p.layout = "jik";
        auto n = normalize(p);
        require(!n.field, "accepted unrecognized layout");
        error_is(n.error, "INPUT_INVALID");
    });
    s.run("tied-diagnostic", [] {
        auto f = ties();
        auto d = diagnose_supplied_snapshots(f, f);
        require(d && !d->position_risk.has_value() && d->additional_solves == 0,
                "assumed unique peak for tied maximum");
    });
    s.run("changed-side", [] {
        auto a = weighted(), b = a;
        b.bindings.front().side = "other";
        auto d = diagnose_supplied_snapshots(a, b);
        require(d && d->missing && !d->old_point_delta_K, "read another material side");
        error_is(*d->missing, "POINT_MISSING");
        near(d->peak_delta_K, 0, "lost peak delta");
    });
    s.run("bad-sink", [] {
        auto f = weighted();
        std::ostream bad(nullptr);
        error_is(api::summarize_dies(f.view(), {}, bad).value(), "PERSISTENCE_FAILED");
    });
    s.run("bad-scratch", [&] {
        auto f = ties();
        std::ostringstream out;
        error_is(api::summarize_dies(f.view(), {}, out, {1, output / "absent"}).value(),
                 "PERSISTENCE_FAILED");
    });
    s.run("bad-request", [] {
        auto f = weighted();
        Request request{{"r", "D1", "design", {0, 0, 0}, "Si-A", "CV-cell/1"}, "prior"};
        std::ostringstream out;
        error_is(api::query_points(f.view(), std::span(&request, 1), out).value(), "INPUT_INVALID");
        require(out.str().empty(), "emitted malformed request");
    });
    s.run("duplicate-saved", [] {
        Saved saved{{"r", "D1", "design", {0, 0, 0}, "Si-A"}, 0, {1}, 30, -5};
        std::array records{saved, saved};
        std::ostringstream out;
        error_is(lookup_saved_points(records, {}, out).value(), "INPUT_INVALID");
    });
    s.run("mapped", [&] {
        auto f = face();
        Request request{{"old", "D1", "material", {4, 5, 6}, "old-side"}, "mapped"};
        CorrespondenceV1 map{request.key, "placement/1", "Si-A", {1, 0.5, 0.5}};
        std::ofstream out(output / "mapped.json");
        checked(api::query_points(f.view(), std::span(&request, 1), out, std::span(&map, 1)));
    });
    s.run("material-history", [&] {
        Key key{"old", "D1", "material", {4, 5, 6}, "old-side"};
        Saved saved{key, 1, {0, 1}, 44.85, 9.85, PointLocation{"Si-A", {1, 0.5, 0.5}}};
        std::vector<Request> requests{{key, "stored"}};
        key.result = "unresolved";
        requests.push_back({key, "incomplete"});
        std::array records{saved, Saved{key, 1, {0, 1}, 44.85, 9.85}};
        std::ofstream out(output / "material-history.json");
        checked(lookup_saved_points(records, requests, out, {1, output}));
    });
    auto f = grid({0, 2, 5}, {0, 2, 4});
    f.temperature = {310, 321, 330, 320};
    f.sources[0].active = {{"b", {1, 1, 4, 4}, 0.5}, {"a", {0, 2, 3, 4}, 0.5}};
    s.report("rectangles", f, 1);
    std::reverse(f.sources[0].active.begin(), f.sources[0].active.end());
    std::reverse(f.bindings[0].parts.begin(), f.bindings[0].parts.end());
    s.report("rectangles-reversed", f, 3);
    auto escaped = weighted();
    escaped.sources.front().die = "D\\\"\n";
    escaped.bindings.front().die = escaped.sources.front().die;
    s.report("escaped", escaped);
}

void readouts(Suite& s) {
    s.report("weighted", weighted());
    s.report("ownership", ownership());
    auto shuffled = ownership();
    std::reverse(shuffled.sources.begin(), shuffled.sources.end());
    s.report("reordered", shuffled, 1);
    s.report("ties", ties(), 1);
    s.report("ties-wide", ties(), 16);
    s.report("multipart", multipart());
    auto f = grid({0, 10}, {0, 10});
    f.temperature = {333.15};
    s.report("no-spots", f);
    f.sources[0].active = {{"A", {0, 0, 6, 10}, 0.5}, {"B", {4, 0, 8, 10}, 0.5}};
    s.report("union", f);
    f.sources[0].active[1].rect_um[2] = 10;
    s.report("covered", f);
    Key key{"old", "D1", "design", {1, 0.5, 0.5}, "Si-A"};
    std::vector<Request> requests{{key, "z"}, {key, "a"}, {key, "z"}};
    key.side = "Si-B";
    requests.push_back({key, "wrong-side"});
    key.side = "Si-A";
    key.frame = "material";
    requests.push_back({key, "no-correspondence"});
    s.report("probes", face(), 2, requests);
    std::reverse(requests.begin(), requests.end());
    s.report("probes-wide", face(), 16, requests);
    s.history();
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    Kokkos::ScopeGuard kokkos;
    Suite s(argv[1]);
    s.run("index", index_adapter);
    s.run("reference", [] {
        auto p = nonsquare();
        p.reference_K.reset();
        auto got = normalize(p);
        require(!got.field, "missing reference silently defaulted");
        error_is(got.error, "REFERENCE_MISSING");
    });
    s.run("bad-reference", [] {
        auto p = nonsquare();
        p.reference_K = std::numeric_limits<double>::infinity();
        auto got = normalize(p);
        require(!got.field, "nonfinite reference silently accepted");
        error_is(got.error, "INPUT_INVALID");
    });
    s.run("rise", [] {
        Prototype p{"ijk", grid({0, 1}), 298.15};
        p.arrays.temperature_kind = "rise";
        p.arrays.temperature = {35.63768216846236};
        auto got = normalize(p);
        require(got.field.has_value(), "expected a normalized prototype rise");
        near(got.field->temperature.at(0), 333.78768216846236, "omitted or repeated reference");
        require(got.field->temperature_kind == "absolute_K", "wrong normalized temperature kind");
    });
    s.run("moved", [] { check_deltas(false); });
    s.run("cell-crossing", [] { check_deltas(true); });
    s.run("temperature-only", [] {
        auto coarse = grid({0, 1});
        auto fine = grid({0, 0.25, 0.75, 1});
        fine.temperature = {309, 310.25, 309};
        fine.source_W = {0.25, 0.5, 0.25};
        auto d = diagnose_supplied_snapshots(coarse, fine);
        require(d && d->temperature_risk && !d->position_risk.value() && d->additional_solves == 0,
                "expected temperature-only risk at the unchanged peak position");
        near(d->peak_delta_K, 0.25, "refinement delta");
    });
    // Pass the exact delta to the predicate. Subtracting two ~300 K doubles
    // would lose the distinction between these three representable values.
    const auto risk = [&](const std::string& name, double delta, bool expected) {
        s.run(name, [&] {
            require(refinement_temperature_risk(delta) == expected,
                    expected ? "expected risk above 0.1 K" : "expected no risk at or below 0.1 K");
        });
    };
    risk("below", std::nextafter(0.1, 0.0), false);
    risk("equal", 0.1, false);
    risk("above", std::nextafter(0.1, 1.0), true);
    risk("cooling", -std::nextafter(0.1, 1.0), true);
    invalid_fields(s);
    readouts(s);
    additional_cases(s, argv[1]);
    s.report("million", million(), 8192);
    return s.status();
}
