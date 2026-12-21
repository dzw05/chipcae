#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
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
int main() {
    const auto top = recover_boundary(6, 1e40, 1, 1, 300, 300, 300);
    if (std::abs(top.out_W - 1) > .002) {
        std::cerr << "high contrast top recovery: " << top.out_W;
        return 1;
    }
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
