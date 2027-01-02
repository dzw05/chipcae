#include "bc6.hpp"
#include "readback.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

static void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
static std::string fixture(const char* name) {
    std::ifstream in(std::string(BC6_FIXTURES) + "/" + name);
    check(bool(in), "fixture unavailable");
    return {std::istreambuf_iterator<char>(in), {}};
}
static std::string replace(std::string s, const std::string& a, const std::string& b) {
    auto p = s.find(a);
    check(p != std::string::npos, "test replacement missing");
    s.replace(p, a.size(), b);
    return s;
}
// 测试专用写回，按定稿 17 位文本生成段；生产入口仍只读。
static std::string roundtrip(const std::string& original, const QJsonObject& evidence) {
    std::ostringstream out;
    out << std::setprecision(17);
    out << original.substr(0, original.find("bc6/1")) << "bc6/1\n";
    for (const auto& value : evidence["faces"].toArray()) {
        auto face = value.toObject();
        out << face["face"].toString().toStdString() << ' '
            << face["kind"].toString().toStdString();
        for (const auto& p : face["parameters"].toArray())
            out << ' ' << p.toDouble();
        out << '\n';
    }
    const auto sources = evidence["sources"].toArray();
    out << "sources " << sources.size() << '\n';
    for (const auto& value : sources) {
        auto source = value.toObject();
        for (auto key : {"source_id", "host_die_id", "kind", "face"})
            out << source[key].toString().toStdString() << ' ';
        out << source["power_W"].toDouble() << '\n';
    }
    out << "end\n";
    return out.str();
}
static bool has(const QJsonObject& o, const char* reason) {
    return o["classes"].toArray().contains(QString(reason));
}
int main() {
    try {
        const auto legacy = fixture("synthetic-legacy.field");
        const auto explicit6 = fixture("synthetic-explicit6.field");
        auto old = spike::classify_fields(legacy, legacy);
        check(has(old, "LEGACY_INSUFFICIENT") && !has(old, "POWER_REVISION"),
              "legacy must lack evidence");
        check(old["labels"].toArray().contains(QString::fromUtf8("旧格式、六面证据不足")),
              "legacy label");
        auto same = spike::classify_fields(explicit6, explicit6);
        check(same["classes"].toArray().isEmpty(), "unchanged explicit6");
        auto replay =
            spike::classify_fields(explicit6, roundtrip(explicit6, same["left"].toObject()));
        check(replay["left"] == replay["right"], "17 digit explicit6 roundtrip");
        check(same["left"].toObject()["sources"].toArray().size() == 2, "roundtrip source count");
        check(same["left"]
                      .toObject()["faces"]
                      .toArray()[2]
                      .toObject()["parameters"]
                      .toArray()[0]
                      .toDouble() == 298.14999999999998,
              "binary64 readback");
        auto boundary = replace(explicit6, "xmin adiabatic", "xmin convective 300 10");
        auto bc = spike::classify_fields(explicit6, boundary);
        check(has(bc, "BOUNDARY_CHANGED") && !has(bc, "POWER_REVISION"), "xmin counterexample");
        check(bc["labels"].toArray().contains(
                  QString::fromUtf8("边界变更：xmin adiabatic→convective 300 10")),
              "boundary label");
        auto power = replace(
            replace(explicit6, "volume - 1", "volume - 1.5"), "surface xmax 2", "surface xmax 1.5");
        auto pw = spike::classify_fields(explicit6, power);
        check(has(pw, "POWER_REVISION") && !has(pw, "BOUNDARY_CHANGED") &&
                  !has(pw, "SOURCE_SET_CHANGED"),
              "constant total redistribution");
        check(pw["powerChanges"].toArray().size() == 2, "all source W deltas");
        check(pw["labels"].toArray().contains(QString::fromUtf8("功率改版：synthetic_s1 1W→1.5W")),
              "power label");
        auto total = replace(replace(explicit6, "3 0\n", "4 0\n"), "volume - 1", "volume - 2");
        check(has(spike::classify_fields(explicit6, total), "POWER_REVISION"),
              "changed total power");
        for (const auto& changed :
             {replace(explicit6, "synthetic_s1", "synthetic_renamed"),
              replace(explicit6, "synthetic_s1 synthetic_d1", "synthetic_s1 synthetic_d2"),
              replace(explicit6, "volume - 1", "surface zmin 1")})
            check(has(spike::classify_fields(explicit6, changed), "SOURCE_SET_CHANGED"),
                  "source identity or support changed");
        auto mixed = replace(replace(power, "xmin adiabatic", "xmin fixed 300"),
                             "synthetic_s1 synthetic_d1",
                             "synthetic_s1 synthetic_d2");
        auto mix = spike::classify_fields(explicit6, mixed);
        check(has(mix, "BOUNDARY_CHANGED") && has(mix, "SOURCE_SET_CHANGED") &&
                  !has(mix, "POWER_REVISION") && mix["powerChanges"].toArray().size() == 2,
              "mixed reasons and W retained without power qualification");
        for (bool reverse : {false, true}) {
            auto missing =
                spike::classify_fields(reverse ? legacy : explicit6, reverse ? explicit6 : legacy);
            check(has(missing, "LEGACY_INSUFFICIENT") && !has(missing, "POWER_REVISION"),
                  "one missing segment");
        }
        const std::pair<const char*, std::string> invalid[] = {
            {"missing face", replace(explicit6, "xmax fixed 300\n", "")},
            {"extra face", replace(explicit6, "sources 2", "zmax adiabatic\nsources 2")},
            {"wrong order",
             replace(
                 explicit6, "xmin adiabatic\nxmax fixed 300", "xmax fixed 300\nxmin adiabatic")},
            {"bad kind", replace(explicit6, "xmin adiabatic", "xmin robin 300 10")},
            {"missing parameter",
             replace(explicit6, "ymin convective 298.14999999999998 10", "ymin convective 300")},
            {"extra parameter", replace(explicit6, "xmin adiabatic", "xmin adiabatic 1")},
            {"zero ambient",
             replace(explicit6, "convective 298.14999999999998 10", "convective 0 10")},
            {"negative h",
             replace(explicit6, "convective 298.14999999999998 10", "convective 300 -1")},
            {"nan", replace(explicit6, "fixed 300", "fixed nan")},
            {"inf", replace(explicit6, "fixed 300", "fixed inf")},
            {"nonfinite ambient",
             replace(explicit6, "convective 298.14999999999998 10", "convective inf 10")},
            {"nonfinite h",
             replace(explicit6, "convective 298.14999999999998 10", "convective 300 nan")},
            {"zero h", replace(explicit6, "convective 298.14999999999998 10", "convective 300 0")},
            {"negative fixed", replace(explicit6, "fixed 300", "fixed -1")},
            {"source extra token", replace(explicit6, "volume - 1", "volume - 1 extra")},
            {"negative source W", replace(explicit6, "volume - 1", "volume - -1")},
            {"zero surface W", replace(explicit6, "surface xmax 2", "surface xmax 0")},
            {"flattened faces", replace(explicit6, "xmin adiabatic\nxmax", "xmin adiabatic xmax")},
            {"zero fixed", replace(explicit6, "fixed 300", "fixed 0")},
            {"unknown host",
             replace(explicit6, "synthetic_s1 synthetic_d1", "synthetic_s1 missing")},
            {"duplicate source", replace(explicit6, "synthetic_s2", "synthetic_s1")},
            {"invalid source id", replace(explicit6, "synthetic_s1", "bad/id")},
            {"W mismatch", replace(explicit6, "volume - 1", "volume - 2")},
            {"nan W", replace(explicit6, "volume - 1", "volume - nan")},
            {"bad volume face", replace(explicit6, "volume - 1", "volume xmin 1")},
            {"bad surface face", replace(explicit6, "surface xmax 2", "surface other 2")},
            {"missing end", replace(explicit6, "end\n", "")},
            {"legacy garbage", legacy + "junk\n"},
            {"zero triple without segment", replace(legacy, "300 298 10", "0 0 0")},
            {"mixed zero triple", replace(explicit6, "0 0 0\n3 0", "0 1 0\n3 0")},
            {"content after end", explicit6 + "extra\n"},
            {"second segment", explicit6 + "bc6/1\n"},
            {"bad count", replace(explicit6, "sources 2", "sources 3")},
            {"duplicate die", replace(explicit6, "synthetic_d2 1", "synthetic_d1 1")},
            {"truncated temperature", replace(legacy, "301\n302\n", "301\n")}};
        for (const auto& [why, bytes] : invalid) {
            bool rejected = false;
            try {
                (void)spike::classify_fields(bytes, explicit6);
            } catch (const std::invalid_argument&) {
                rejected = true;
            }
            check(rejected, why);
        }
        // 热平衡既有严格 <1e-9 W 门两侧，不另定容差。
        (void)spike::classify_fields(explicit6,
                                     replace(explicit6, "volume - 1", "volume - 1.0000000005"));
        bool rejected = false;
        try {
            (void)spike::classify_fields(explicit6,
                                         replace(explicit6, "volume - 1", "volume - 1.000000002"));
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        check(rejected, "heat balance tolerance");
        const auto comparison = fixture("../../../../io/screen_compare/fixtures/comparison.json");
        QJsonObject geometry{{"dies", QJsonArray{QJsonObject{{"die_id", "D1"}}}}};
        auto absent = spike::readback(comparison, "V01", "V02", geometry);
        check(has(absent["fieldChangeEvidence"].toObject(), "LEGACY_INSUFFICIENT"),
              "comparison alone lacks six-face evidence");
        auto model = spike::readback(comparison, "V01", "V02", geometry, explicit6, boundary);
        check(has(model["fieldChangeEvidence"].toObject(), "BOUNDARY_CHANGED"),
              "readback classification integration");
        check(model["fieldChangeLabels"].toString().contains(QString::fromUtf8("边界变更：xmin")),
              "readback display label");
        check(!model["eligible"].toBool(), "isolation must not grant eligibility");
        check(!model["comparisonEvidence"].toObject().contains("fieldChangeEvidence"),
              "strict comparison keys unchanged");
        std::cout << "synthetic bc6: positive, classification and " << std::size(invalid)
                  << " rejection cases passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
