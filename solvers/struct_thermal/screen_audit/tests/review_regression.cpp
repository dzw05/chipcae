#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <hdf5.h>
#include <iostream>
#include <limits>
using namespace chipcae::solvers::struct_thermal::screen_audit::v1;
class VolumeSink final : public AuditSinkV1 {
public:
    bool saw_volume = false, saw_density = false;
    Error begin(const std::string&, const std::string&, std::span<const std::size_t>) override {
        return {};
    }
    Error write(const std::string& path, std::size_t, std::span<const std::byte> bytes) override {
        if (path != "/cv/volume_m3" && path != "/cv/q_vol_W_m3")
            return {};
        const double expected = path == "/cv/volume_m3" ? .75 : 2.;
        const auto bits = std::bit_cast<std::uint64_t>(expected);
        if (bytes.size() != 8)
            return {"test", "volume column length"};
        for (std::size_t i = 0; i < 8; ++i)
            if (std::to_integer<unsigned>(bytes[i]) != ((bits >> (8 * i)) & 255))
                return {"test", "production volume or density bytes changed"};
        (path == "/cv/volume_m3" ? saw_volume : saw_density) = true;
        return {};
    }
    Error text(const std::string&, const std::string&) override { return {}; }
    Error finish(std::vector<LogicalArrayV1>&) override { return {}; }
};

namespace {
bool utf8_key_order_regression() {
    // The canonical preimage must serialize keys as a, U+E000, U+10000.
    const std::string expected =
        "[\"test\",\"screen-c14n/1\",{\"a\":1,\"\xee\x80\x80\":2,\"\xf0\x90\x80\x80\":3}]";
    std::string expected_digest, actual_digest;
    if (digest_bytes(std::as_bytes(std::span(expected.data(), expected.size())), expected_digest))
        return false;
    for (const std::string input : {"{\"\xf0\x90\x80\x80\":3,\"a\":1,\"\xee\x80\x80\":2}",
                                    "{\"a\":1,\"\xee\x80\x80\":2,\"\xf0\x90\x80\x80\":3}"}) {
        if (canonical_digest("test", input, actual_digest) || actual_digest != expected_digest) {
            std::cerr << "FAIL canonical UTF8 key order: expected a, U+E000, U+10000\n";
            return false;
        }
    }
    std::cout << "PASS canonical UTF8 key order and handwritten preimage digest\n";
    return true;
}
bool finish_atomicity_regression() {
    bool passed = true;
    for (bool prepopulated : {false, true}) {
        const auto file =
            std::filesystem::temp_directory_path() /
            ("audit-finish-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".h5");
        Error error;
        auto sink = make_hdf5_sink(file.string(), 7, error);
        const std::array<std::size_t, 1> shape{2};
        const std::array<std::byte, 2> bytes{std::byte{1}, std::byte{2}};
        if (error || !sink || sink->begin("/a_complete", "u1", shape) ||
            sink->begin("/z_truncated", "u1", shape) || sink->write("/a_complete", 0, bytes) ||
            sink->write("/z_truncated", 0, std::span(bytes).first(1))) {
            std::cerr << "FAIL finish regression setup\n";
            passed = false;
        } else {
            const LogicalArrayV1 sentinel{"/original", "u1", {5}, "original digest"};
            std::vector<LogicalArrayV1> arrays;
            if (prepopulated)
                arrays.push_back(sentinel);
            const auto result = sink->finish(arrays);
            const bool unchanged = prepopulated
                                       ? arrays.size() == 1 && arrays[0].path == sentinel.path &&
                                             arrays[0].dtype == sentinel.dtype &&
                                             arrays[0].shape == sentinel.shape &&
                                             arrays[0].sha256 == sentinel.sha256
                                       : arrays.empty();
            if (!result || result.reason != "truncated logical array" || !unchanged) {
                std::cerr << "FAIL finish preserves " << (prepopulated ? "existing" : "empty")
                          << " arrays after later truncated dataset\n";
                passed = false;
            }
        }
        sink.reset();
        std::filesystem::remove(file);
    }
    if (passed)
        std::cout << "PASS finish preserves empty and existing arrays on failure\n";
    return passed;
}

bool review_61828d4d_regressions() {
    // Review 61828d4d follow-ups: lock the behaviour each MUST questioned.
    bool passed = true;
    auto fail = [&](const char* what) {
        std::cerr << "FAIL review 61828d4d: " << what << "\n";
        passed = false;
    };
    // MUST-1: exact alias rejected; abutting (disjoint) buffers accepted.
    std::array<double, 8> buf{0, 1, 2, 3, 4, 5, 6, 7};
    for (bool forward : {false, true}) {
        if (!permute({2, 2, 1},
                     std::span<const double>(buf.data(), 4),
                     forward,
                     std::span<double>(buf.data(), 4)))
            fail("permute accepted in == out");
        if (permute({2, 2, 1},
                    std::span<const double>(buf.data(), 4),
                    forward,
                    std::span<double>(buf.data() + 4, 4)) ||
            permute({2, 2, 1},
                    std::span<const double>(buf.data() + 4, 4),
                    forward,
                    std::span<double>(buf.data(), 4)))
            fail("permute rejected abutting disjoint buffers");
    }
    // MUST-2: exact mirrors are the long double side fluxes, not rounded doubles.
    for (auto [a, b, u, v] :
         {std::array<double, 4>{3, 7, .1, .7}, std::array<double, 4>{1e-3, 5e2, 1. / 3, 2. / 3}}) {
        const auto r = recover_internal(a, b, u, v);
        if (r.exact_lo !=
                static_cast<long double>(a) * (static_cast<long double>(u) - r.exact_xf) ||
            r.exact_hi !=
                static_cast<long double>(b) * (static_cast<long double>(v) - r.exact_xf) ||
            r.out_lo_W != static_cast<double>(r.exact_lo) ||
            r.out_hi_W != static_cast<double>(r.exact_hi))
            fail("recover_internal exact mirrors");
    }
    // MUST-5: overlong four-byte UTF-8 key rejected.
    std::string digest;
    if (!canonical_digest("test", "{\"\xf0\x80\x80\x80\":1}", digest) ||
        !canonical_digest("test", "{\"\xf0\x8f\xbf\xbf\":1}", digest))
        fail("overlong four-byte UTF-8 accepted");
    // MUST-4: a finished sink holds no open dataset handles.
    const auto file =
        std::filesystem::temp_directory_path() /
        ("audit-handles-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".h5");
    {
        Error error;
        auto sink = make_hdf5_sink(file.string(), 7, error);
        const std::array<std::size_t, 1> shape{2};
        const std::array<std::byte, 2> bytes{std::byte{1}, std::byte{2}};
        std::vector<LogicalArrayV1> arrays;
        if (error || !sink || sink->begin("/a", "u1", shape) || sink->begin("/b", "u1", shape) ||
            sink->write("/a", 0, bytes) || sink->write("/b", 0, bytes) || sink->finish(arrays))
            fail("sink handle regression setup");
        else if (H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_DATASET) != 0)
            fail("finished sink still holds open dataset handles");
        else if (!sink->begin("/c", "u1", shape))
            fail("finished sink accepted a new dataset");
    }
    std::filesystem::remove(file);
    // MUST-7: each overflow scenario reaches its specific guard.
    const std::array<double, 2> unit{0, 1}, large{0, 1e200};
    const std::array<SourceBoxV1, 1> one{{{{0, 0, 0}, {2e200, 2e200, 2e200}, 1}}};
    const std::array<SourceInjectionV1, 1> none{{{0, 0, 0}}};
    struct Case {
        std::array<std::span<const double>, 3> axes;
        double density;
        const char* reason;
    };
    for (const auto& c : {Case{{large, large, unit}, 1, "nonfinite derived volume"},
                          Case{{large, unit, unit}, 1e200, "nonfinite derived power or moment"}}) {
        auto box = one;
        box[0].density_W_m3 = c.density;
        unsigned callbacks = 0;
        const auto e =
            source_intersections(c.axes, box, none, [&](const SourceIntersectionV1&) -> Error {
                ++callbacks;
                return {};
            });
        if (e.reason != c.reason || callbacks) {
            std::cerr << "  got stage=" << e.stage << " reason=" << e.reason << "\n";
            fail(c.reason);
        }
    }
    if (passed)
        std::cout << "PASS review 61828d4d: alias/abut, exact mirrors, overlong UTF-8, "
                     "sink handles, overflow guards\n";
    return passed;
}
} // namespace

int main() {
    const bool key_order_passed = utf8_key_order_regression();
    const bool finish_passed = finish_atomicity_regression();
    if (!key_order_passed || !finish_passed)
        return 45;
    if (!review_61828d4d_regressions())
        return 46;
    for (bool reverse : {false, true}) {
        const auto face =
            reverse ? recover_internal(1e40, 1, 0, 1e40) : recover_internal(1, 1e40, 1e40, 0);
        if (std::abs(face.xf - 1) > 1e-10) {
            std::cerr << "high contrast internal face cancellation\n";
            return 20;
        }
    }
    const auto independent = recover_internal(3, 7, 1, 2);
    if (independent.exact_lo != 3.L * (1.L - independent.exact_xf) ||
        independent.exact_hi != 7.L * (2.L - independent.exact_xf))
        return 40;
    std::array<double, 5> overlap{0, 1, 2, 3, 4};
    for (bool forward : {false, true}) {
        if (!permute({2, 2, 1},
                     std::span<const double>(overlap.data(), 4),
                     forward,
                     std::span<double>(overlap.data() + 1, 4)) ||
            !permute({2, 2, 1},
                     std::span<const double>(overlap.data() + 1, 4),
                     forward,
                     std::span<double>(overlap.data(), 4)))
            return 21;
    }
    const auto top = recover_boundary(6, 1e40, 1, 1, 300, 300, 300);
    if (std::abs(top.out_W - 1) > .002) {
        std::cerr << "high contrast top recovery: " << top.out_W;
        return 1;
    }
    for (const auto& lock :
         {R"({"method":"cc_struct_tpfa/1","checks":["a","a"],"signatures":[{},{}]})",
          R"({"method":"cc_struct_tpfa/1","checks":[],"signatures":[{},{}]})",
          R"({"method":"cc_struct_tpfa/1","checks":["a"],"signatures":[]})",
          R"({"method":"fvm_hmm_face/1","checks":["a"],"signatures":[{},{}]})"})
        if (!validate_publication_lock(lock, "cc_struct_tpfa/1"))
            return 23;
    const std::string valid_lock =
        R"({"method":"cc_struct_tpfa/1","checks":["a"],"signatures":[{"signer":"solver","signature":"a"},{"signer":"verifier","signature":"b"}]})";
    if (validate_publication_lock(valid_lock, "cc_struct_tpfa/1"))
        return 30;
    for (const std::string signatures :
         {"[null,null]",
          "[{},{}]",
          R"([{"signer":"solver","signature":"a"},{"signer":"solver","signature":"b"}])",
          R"([{"signer":"","signature":"a"},{"signer":"verifier","signature":"b"}])"}) {
        auto lock = valid_lock;
        lock.replace(lock.find("[{"), lock.size() - lock.find("[{") - 1, signatures);
        if (!validate_publication_lock(lock, "cc_struct_tpfa/1"))
            return 31;
    }
    const auto tiny = check_halfcell(1, 1, 1, 2e-310, 2e-310, 1e-310);
    const auto robin = recover_boundary(6, 2e-310, 2e-310, 1, 300, 300, 300);
    if (std::abs(tiny.G / 1e-310 - 1) > 1e-10 || std::abs(robin.diag / 1e-310 - 1) > 1e-10)
        return 32;
    std::string digest;
    if (digest_bytes({}, digest) ||
        digest != "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855")
        return 6;
    for (const auto& bad : {std::string("{\"\xc0\xaf\":0}"),
                            std::string("{\"\xed\xa0\x80\":0}"),
                            std::string("{\"\xf4\x90\x80\x80\":0}")})
        if (!canonical_digest("test", bad, digest))
            return 7;

    // Empty objects exercise the cursor stack; malformed objects are parse errors.
    for (const auto& good : {"{}", "{\"nested\":{}}", "[{}]", "{\"é\":0}"})
        if (canonical_digest("test", good, digest))
            return 8;
    for (const auto& bad :
         {"}", "{", "{\"a\":0,\"a\":1}", "{\"\xe2\x28\xa1\":0}", "{\"\xe2\x82\":0}"})
        if (!canonical_digest("test", bad, digest))
            return 9;
    const std::array<double, 2> unit{0, 1};
    const std::array<SourceBoxV1, 1> boxes{{{{0, 0, 0}, {1, 1, 1}, 2}}};
    const std::array<SourceInjectionV1, 1> zero{{{0, 0, 0}}};
    unsigned seen = 0;
    auto check = [&](const SourceIntersectionV1& r) -> Error {
        ++seen;
        if (std::abs(r.actual_W) > 1e-10 || std::abs(r.geometry_W - 2) > 1e-10 ||
            std::abs(r.load_moment[0]) > 1e-10)
            return {"test", "zero injection changed"};
        return {};
    };
    if (source_intersections({unit, unit, unit}, boxes, zero, check) || seen != 1)
        return 10;
    if (!source_intersections({unit, unit, unit}, boxes, {}, check))
        return 11;
    for (int scenario = 0; scenario < 4; ++scenario) {
        const std::array<double, 2> large{0, 1e200}, shifted{1e200, 2e200};
        auto overflow_boxes = boxes;
        overflow_boxes[0].hi = {2e200, 2e200, 2e200};
        overflow_boxes[0].density_W_m3 = scenario == 1 ? 1e200 : scenario == 3 ? 0 : 1;
        auto actual = zero;
        actual[0].actual_W = scenario == 3 ? 1e200 : 0;
        std::array<std::span<const double>, 3> axes{large, unit, unit};
        if (scenario == 0)
            axes = {large, large, unit};
        if (scenario >= 2)
            axes = {shifted, unit, unit};
        unsigned callbacks = 0;
        if (!source_intersections(axes,
                                  overflow_boxes,
                                  actual,
                                  [&](const SourceIntersectionV1&) -> Error {
                                      ++callbacks;
                                      return {};
                                  }) ||
            callbacks)
            return 33;
    }
    for (const auto widths : {std::array<double, 3>{1e-200, 1e-200, 1e200},
                              std::array<double, 3>{1e200, 1e200, 1e-200}}) {
        std::array<std::array<double, 2>, 3> ax{{{0, widths[0]}, {0, widths[1]}, {0, widths[2]}}};
        const std::array<SourceBoxV1, 1> box{{{{0, 0, 0}, widths, 0}}};
        unsigned calls = 0;
        if (source_intersections({ax[0], ax[1], ax[2]},
                                 box,
                                 zero,
                                 [&](const SourceIntersectionV1& r) -> Error {
                                     ++calls;
                                     if (std::abs(r.volume_m3 / (widths[0]) - 1) > 1e-10)
                                         return {"test", "scaled volume"};
                                     return {};
                                 }) ||
            calls != 1)
            return 41;
    }
    for (int scenario = 0; scenario < 3; ++scenario) {
        const std::array<double, 2> small{0, 1e-200};
        auto box = boxes;
        box[0].density_W_m3 = scenario == 1 ? 1e-200 : 1;
        auto actual = zero;
        actual[0].actual_W = scenario == 2 ? 1e-200 : 0;
        unsigned callbacks = 0;
        if (!source_intersections({small, scenario == 0 ? small : unit, unit},
                                  box,
                                  scenario == 0 ? std::span<const SourceInjectionV1>{} : actual,
                                  [&](const SourceIntersectionV1&) -> Error {
                                      ++callbacks;
                                      return {};
                                  }) ||
            callbacks)
            return 43;
    }
    auto file =
        std::filesystem::temp_directory_path() /
        ("audit-nul-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".h5");
    Error error;
    auto sink = make_hdf5_sink(file.string(), 7, error);
    if (error || !sink)
        return 12;
    const std::array<std::size_t, 1> dims{1};
    if (!sink->begin(std::string("/valid\0hidden", 13), "f8", dims))
        return 13;
    sink.reset();
    std::filesystem::remove(file);
    sink = make_hdf5_sink(file.string(), 7, error);
    if (error || !sink)
        return 14;
    if (!sink->text(std::string("/meta\0hidden", 12), "value"))
        return 15;
    sink.reset();
    std::filesystem::remove(file);
    std::cout << "PASS empty/nested JSON and UTF8; reject malformed/duplicate/invalid UTF8\n"
                 "PASS explicit zero source; reject missing source and embedded NUL\n";
    StructuredProductionViewV1 v{};
    v.order_json =
        R"({"grid":"jik","directions":["-x","+x","-y","+y","-z","+z"],"precision":"binary64","rounding":"nearest","sum":"compensated"})";
    v.mg_json = R"({"pc":"none","arrays":[]})";
    v.binding_json = R"({"attempt_id":"regression","native_version":"test/1"})";
    v.directions = {0, 1, 2, 3, 4, 5};
    if (validate_metadata(v))
        return 2;
    const std::array<std::byte, 8> raw_bytes{};
    const std::array<std::size_t, 1> raw_shape{1};
    const std::array<RawArrayViewV1, 1> raw{{{"/struct/mg_arrays/a", "f8", raw_shape, raw_bytes}}};
    v.raw_arrays = raw;
    for (
        const auto* bad :
        {R"({"pc":"mg","arrays":["/struct/mg_arrays/a"],"levels":null,"application_order":null})",
         R"({"pc":"mg","arrays":["/struct/mg_arrays/a"],"levels":[],"application_order":[]})",
         R"({"pc":"mg","arrays":["/struct/mg_arrays/a"],"levels":["/struct/mg_arrays/missing"],"application_order":["/struct/mg_arrays/a"]})"}) {
        v.mg_json = bad;
        if (!validate_metadata(v))
            return 42;
    }
    v.mg_json =
        R"({"pc":"mg","arrays":["/struct/mg_arrays/a"],"levels":["/struct/mg_arrays/a"],"application_order":[{"path":"/struct/mg_arrays/a"}]})";
    if (validate_metadata(v))
        return 44;
    v.raw_arrays = {};
    v.mg_json = R"({"pc":"none","arrays":[]})";
    // Nonuniform geometry deliberately differs from the supplied native volume:
    // audit serialization must preserve production bytes, not recompute geometry.
    const std::array<double, 2> wide{0, 2};
    const std::array<double, 1> zeros{0}, source{1.5}, volumes{.75};
    const std::array<BlockV1, 1> blocks{{{0, 0, 0, 0, {0, 1, 0, 1, 0, 1}}}};
    const std::array<TensorV1, 1> tensors{{{0, {1, 1, 1}}}};
    const std::array<StructuredBoundaryV1, 6> boundaries{
        {{0, 1, 0, 0}, {0, 2, 0, 0}, {0, 3, 0, 0}, {0, 4, 0, 0}, {0, 5, 2, 0}, {0, 6, 2. / 3., 0}}};
    v.axes = {wide, unit, unit};
    v.G = {zeros, zeros, zeros};
    v.x = zeros;
    v.rhs = source;
    v.source = source;
    v.blocks = blocks;
    v.tensors = tensors;
    v.boundary = boundaries;
    v.reference_K = v.bottom_K = v.ambient_K = 300;
    v.h = 1;
    v.rated_W = 0;
    v.volume_m3 = volumes;
    VolumeSink volume_sink;
    StructuredResultV1 result;
    std::vector<LogicalArrayV1> arrays;
    if (auto e = write_audit(v, volume_sink, result, arrays)) {
        std::cerr << e.reason;
        return 16;
    }
    if (!volume_sink.saw_volume || !volume_sink.saw_density)
        return 17;
    const double tiny_volume = 1e-310;
    v.volume_m3 = std::span<const double>(&tiny_volume, 1);
    if (!write_audit(v, volume_sink, result, arrays))
        return 34;
    v.volume_m3 = volumes;
    for (double bad : {0.,
                       -1.,
                       std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()}) {
        v.volume_m3 = std::span<const double>(&bad, 1);
        if (!validate(v))
            return 18;
    }
    v.volume_m3 = {};
    if (!validate(v))
        return 19;
    std::cout << "PASS original production volume/density bytes; reject missing/invalid volumes\n";
    const std::array<double, 3> two_axis{0, 1, 2};
    const std::array<double, 2> two_zero{0, 0}, two_g{1, 0}, huge_rhs{1.4e308, 1.4e308},
        two_volume{1, 1};
    const std::array<BlockV1, 1> two_blocks{{{0, 0, 0, 0, {0, 2, 0, 1, 0, 1}}}};
    std::vector<StructuredBoundaryV1> two_boundary;
    enumerate({2, 1, 1}, [&](const Face& f) -> Error {
        if (f.side)
            two_boundary.push_back(
                {f.lo, static_cast<unsigned char>(f.side), 0, f.side == 5 ? 1.4e308 : 0});
        return {};
    });
    std::sort(two_boundary.begin(), two_boundary.end(), [](const auto& a, const auto& b) {
        return std::pair{a.cv, a.side} < std::pair{b.cv, b.side};
    });
    v.axes = {two_axis, unit, unit};
    v.x = v.source = two_zero;
    v.rhs = huge_rhs;
    v.G = {two_g, two_zero, two_zero};
    v.volume_m3 = two_volume;
    v.blocks = two_blocks;
    v.boundary = two_boundary;
    if (replay_and_recover(v, result, [](const FaceEvidenceV1&) -> Error { return {}; }) ||
        !std::isfinite(result.residual_relative) ||
        std::abs(result.residual_relative - 1) > 1e-10 || result.numerical_comparators_pass)
        return 22;
    const std::array<double, 2> ones{1, 1};
    v.x = ones;
    for (auto& b : two_boundary)
        if (b.side == 5)
            b.diag = 1.4e308 - 1e300;
    const double expected_relative = (1.4e308 - (1.4e308 - 1e300)) / 1.4e308;
    if (replay_and_recover(v, result, [](const FaceEvidenceV1&) -> Error { return {}; }) ||
        std::abs(result.residual_relative - expected_relative) > 1e-20 ||
        compare(Gate::residual, result.residual_relative))
        return 24;
    std::cout
        << "PASS high contrast both orientations; reject partial alias; scaled huge RHS norm\n";
    const std::array<TensorV1, 1> tiny_tensor{{{0, {1e-310, 1e-310, 1e-310}}}};
    const std::array<double, 2> tiny_g{1e-310, 0};
    v.tensors = tiny_tensor;
    v.x = v.source = v.rhs = two_zero;
    v.G = {tiny_g, two_zero, two_zero};
    for (auto& b : two_boundary)
        b.diag = b.rhs = 0;
    bool internal_seen = false;
    if (replay_and_recover(v,
                           result,
                           [&](const FaceEvidenceV1& f) -> Error {
                               if (f.face.hi >= 0) {
                                   internal_seen = true;
                                   if (std::abs(f.independent_G / 1e-310 - 1) > 1e-10)
                                       return {"test", "tiny independent G"};
                               }
                               return {};
                           }) ||
        !internal_seen)
        return 35;
    v.directions = {1, 0, 2, 3, 4, 5};
    if (!validate_metadata(v))
        return 3;
    v.directions = {0, 1, 2, 3, 4, 5};
    v.binding_json = "{}";
    if (!validate_metadata(v))
        return 4;
    v.order_json = "{}";
    if (!validate_metadata(v))
        return 5;
}
