#include "ReviewExcerpt.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <cstdio>

namespace {

int g_failures = 0;

QJsonObject parse(const char* json) {
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(json), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        std::fprintf(
            stderr, "FAIL: invalid test JSON: %s\n", error.errorString().toUtf8().constData());
        ++g_failures;
        return QJsonObject();
    }
    return doc.object();
}

QByteArray compact(const QJsonObject& obj) {
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

void expectCompact(const QJsonObject& actual, const QByteArray& expected, const char* label) {
    const QByteArray got = compact(actual);
    if (got != expected) {
        std::fprintf(stderr,
                     "FAIL: %s\n  expected: %s\n  actual:   %s\n",
                     label,
                     expected.constData(),
                     got.constData());
        ++g_failures;
    }
}

void expectRejected(const QJsonObject& model, const char* label) {
    const QJsonObject out = chipcae::desktop::screen_compare_v1::exportReviewExcerpt(model);
    const bool ok =
        out.keys() == QStringList({QStringLiteral("accepted"), QStringLiteral("reason")}) &&
        out.value(QStringLiteral("accepted")) == QJsonValue(false) &&
        out.value(QStringLiteral("reason")).isString() &&
        !out.value(QStringLiteral("reason")).toString().isEmpty();
    if (!ok) {
        std::fprintf(stderr,
                     "FAIL: %s (expected only accepted=false and non-empty reason): %s\n",
                     label,
                     compact(out).constData());
        ++g_failures;
    }
}

} // namespace

int main() {
    using chipcae::desktop::screen_compare_v1::exportReviewExcerpt;

    const QJsonObject sample = parse(R"json({
      "schema": "screen_compare_view/1",
      "left": {
        "result_id": "r-left",
        "version": "7",
        "purpose": "baseline",
        "source": "synthetic"
      },
      "right": {
        "result_id": "r-right",
        "version": "8",
        "purpose": "candidate",
        "source": "synthetic"
      },
      "dies": [
        {
          "die_id": "DieA",
          "block_id": 1,
          "layer": "L1",
          "material": "Si",
          "volume": 1.0,
          "power": 0.0,
          "sources": []
        }
      ],
      "layers": ["L1"],
      "materials": ["Si"],
      "eligible": false,
      "readings": "70.0 \u00b0C",
      "cases": [
        {"meshChanged": true, "missingSameSide": false, "insufficientEvidence": false},
        {"meshChanged": false, "missingSameSide": true, "insufficientEvidence": false},
        {"meshChanged": false, "missingSameSide": false, "insufficientEvidence": true},
        {"meshChanged": true, "missingSameSide": true, "insufficientEvidence": true}
      ],
      "missing": {"meshChanged": true, "missingSameSide": true, "insufficientEvidence": true},
      "temperatureLimit": null
    })json");

    const QByteArray expectedSample =
        R"json({"accepted":true,"dies":[{"die_id":"DieA","sources":[]}],"eligible":false,"left":{"purpose":"baseline","result_id":"r-left","source":"synthetic","version":"7"},"missing":["dies[DieA].sources","insufficientEvidence","missingSameSide","temperatureLimit"],"qualified":false,"right":{"purpose":"candidate","result_id":"r-right","source":"synthetic","version":"8"},"schema":"screen_compare_excerpt/1"})json";

    expectCompact(exportReviewExcerpt(sample), expectedSample, "sample model");

    QJsonObject badSchema = sample;
    badSchema.insert(QStringLiteral("schema"), QStringLiteral("screen_compare_view/2"));
    expectRejected(badSchema, "schema mismatch");

    QJsonObject missingSchema = sample;
    missingSchema.remove(QStringLiteral("schema"));
    expectRejected(missingSchema, "missing schema");

    QJsonObject numericSchema = sample;
    numericSchema.insert(QStringLiteral("schema"), QJsonValue(1.0));
    expectRejected(numericSchema, "non-string schema");

    QJsonObject badLeft = sample;
    badLeft.insert(QStringLiteral("left"), QJsonArray());
    expectRejected(badLeft, "left not object");

    QJsonObject badRight = sample;
    badRight.insert(QStringLiteral("right"), QStringLiteral("nope"));
    expectRejected(badRight, "right not object");

    QJsonObject badDies = sample;
    badDies.insert(QStringLiteral("dies"), QJsonObject());
    expectRejected(badDies, "dies not array");

    const QJsonObject sideFields = parse(R"json({
      "schema": "screen_compare_view/1",
      "left": {"result_id": "r-left", "purpose": "baseline", "source": "synthetic"},
      "right": {"result_id": "r-right", "version": "8", "purpose": "candidate", "source": 123},
      "dies": [],
      "temperatureLimit": 80
    })json");
    expectCompact(
        exportReviewExcerpt(sideFields),
        R"json({"accepted":true,"dies":[],"eligible":false,"left":{"purpose":"baseline","result_id":"r-left","source":"synthetic","version":null},"missing":["left.version","right.source"],"qualified":false,"right":{"purpose":"candidate","result_id":"r-right","source":null,"version":"8"},"schema":"screen_compare_excerpt/1"})json",
        "left missing version and right.source numeric");

    const QJsonObject dieIssues = parse(R"json({
      "schema": "screen_compare_view/1",
      "left": {"result_id": "a", "version": "1", "purpose": "p", "source": "s"},
      "right": {"result_id": "b", "version": "2", "purpose": "p", "source": "s"},
      "dies": [
        {"die_id": "DieA", "sources": []},
        {"die_id": "DieB", "sources": "none"},
        {"power": "1"},
        {"die_id": 42, "sources": ["s1"]}
      ],
      "temperatureLimit": 0
    })json");
    expectCompact(
        exportReviewExcerpt(dieIssues),
        R"json({"accepted":true,"dies":[{"die_id":"DieA","sources":[]},{"die_id":"DieB","sources":[]},{"die_id":null,"sources":[]},{"die_id":null,"sources":["s1"]}],"eligible":false,"left":{"purpose":"p","result_id":"a","source":"s","version":"1"},"missing":["dies[2].die_id","dies[2].sources","dies[3].die_id","dies[DieA].sources","dies[DieB].sources"],"qualified":false,"right":{"purpose":"p","result_id":"b","source":"s","version":"2"},"schema":"screen_compare_excerpt/1"})json",
        "die sources empty, missing and non-string die_id");

    const QJsonObject forced = parse(R"json({
      "schema": "screen_compare_view/1",
      "left": {"result_id": "a", "version": "1", "purpose": "p", "source": "s"},
      "right": {"result_id": "b", "version": "2", "purpose": "p", "source": "s"},
      "dies": [],
      "cases": [
        {"meshChanged": true, "missingSameSide": 0, "insufficientEvidence": false},
        {"meshChanged": true, "missingSameSide": false, "insufficientEvidence": true}
      ],
      "missing": {"meshChanged": true, "missingSameSide": 0, "insufficientEvidence": true},
      "temperatureLimit": 0,
      "eligible": true,
      "qualified": true
    })json");
    expectCompact(
        exportReviewExcerpt(forced),
        R"json({"accepted":true,"dies":[],"eligible":false,"left":{"purpose":"p","result_id":"a","source":"s","version":"1"},"missing":["insufficientEvidence"],"qualified":false,"right":{"purpose":"p","result_id":"b","source":"s","version":"2"},"schema":"screen_compare_excerpt/1"})json",
        "temperatureLimit 0, eligible/qualified forced false, meshChanged ignored");

    QJsonObject noLimit = forced;
    noLimit.remove(QStringLiteral("temperatureLimit"));
    expectCompact(
        exportReviewExcerpt(noLimit),
        R"json({"accepted":true,"dies":[],"eligible":false,"left":{"purpose":"p","result_id":"a","source":"s","version":"1"},"missing":["insufficientEvidence","temperatureLimit"],"qualified":false,"right":{"purpose":"p","result_id":"b","source":"s","version":"2"},"schema":"screen_compare_excerpt/1"})json",
        "temperatureLimit key absent");

    // Counterexample 1: the real active model carries top-level "missing" and no cases[].
    const QJsonObject activeNoCases = parse(R"json({
      "schema": "screen_compare_view/1",
      "left": {"result_id": "a", "version": "1", "purpose": "p", "source": "s"},
      "right": {"result_id": "b", "version": "2", "purpose": "p", "source": "s"},
      "dies": [],
      "missing": {"meshChanged": false, "missingSameSide": true, "insufficientEvidence": true},
      "temperatureLimit": 0
    })json");
    expectCompact(
        exportReviewExcerpt(activeNoCases),
        R"json({"accepted":true,"dies":[],"eligible":false,"left":{"purpose":"p","result_id":"a","source":"s","version":"1"},"missing":["insufficientEvidence","missingSameSide"],"qualified":false,"right":{"purpose":"p","result_id":"b","source":"s","version":"2"},"schema":"screen_compare_excerpt/1"})json",
        "active missing true without cases");

    // Counterexample 2: an inactive fixture variant is true while the active state is false.
    const QJsonObject inactiveOnly = parse(R"json({
      "schema": "screen_compare_view/1",
      "left": {"result_id": "a", "version": "1", "purpose": "p", "source": "s"},
      "right": {"result_id": "b", "version": "2", "purpose": "p", "source": "s"},
      "dies": [],
      "cases": [
        {"meshChanged": false, "missingSameSide": true, "insufficientEvidence": true}
      ],
      "missing": {"meshChanged": false, "missingSameSide": false, "insufficientEvidence": false},
      "temperatureLimit": 0
    })json");
    expectCompact(
        exportReviewExcerpt(inactiveOnly),
        R"json({"accepted":true,"dies":[],"eligible":false,"left":{"purpose":"p","result_id":"a","source":"s","version":"1"},"missing":[],"qualified":false,"right":{"purpose":"p","result_id":"b","source":"s","version":"2"},"schema":"screen_compare_excerpt/1"})json",
        "inactive variant true, active false");

    const QByteArray before = compact(sample);
    const QJsonObject first = exportReviewExcerpt(sample);
    const QJsonObject second = exportReviewExcerpt(sample);
    const QByteArray after = compact(sample);
    expectCompact(first, expectedSample, "determinism first call");
    if (compact(first) != compact(second)) {
        std::fprintf(stderr, "FAIL: repeated calls differ\n");
        ++g_failures;
    }
    if (before != after) {
        std::fprintf(stderr, "FAIL: input model was modified\n");
        ++g_failures;
    }

    return g_failures == 0 ? 0 : 1;
}
