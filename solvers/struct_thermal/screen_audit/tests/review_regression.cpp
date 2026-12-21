#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
using namespace chipcae::solvers::struct_thermal::screen_audit::v1;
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
