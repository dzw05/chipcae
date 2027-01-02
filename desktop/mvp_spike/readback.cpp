#include "readback.hpp"

#include "../../io/screen_compare/internal/types.hpp"
#include "bc6.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QStringList>
#include <stdexcept>
namespace spike {
QJsonObject readback(std::string_view bytes,
                     const QString& leftDesign,
                     const QString& rightDesign,
                     const QJsonObject& geometry) {
    using namespace chipcae::screen_compare::internal;
    auto validated = read_comparison(bytes); // strict duplicate, schema and digest checks
    std::string encoded;
    validated.dump(encoded);
    auto input = QJsonDocument::fromJson(QByteArray::fromStdString(encoded)).object();
    QJsonObject out = geometry;
    out["schema"] = "screen_compare_view/1";
    int index = 0;
    for (auto side : {"left", "right"}) {
        auto binding = input[side].toObject();
        auto expected = index == 0 ? leftDesign : rightDesign;
        if (expected.isEmpty() || binding["design_id"].toString() != expected)
            throw std::runtime_error("design binding mismatch");
        out[side] = QJsonObject{{"result_id", binding["result_id"]},
                                {"version", binding["design_id"]},
                                {"purpose", index == 0 ? "baseline" : "candidate"},
                                {"source", "comparison/1 synthetic fixture"}};
        ++index;
    }
    const auto dies = input["dies"].toArray();
    const auto boundDies = geometry["dies"].toArray();
    if (dies.size() != boundDies.size())
        throw std::runtime_error("die binding mismatch");
    QSet<QString> boundIds;
    for (const auto& value : boundDies) {
        const auto id = value.toObject()["die_id"].toString();
        if (id.isEmpty() || boundIds.contains(id))
            throw std::runtime_error("duplicate or missing die binding");
        boundIds.insert(id);
    }
    // The strict codec checks probe die/source identities and attributes every null.
    // Match by identity, not by position in the caller's display geometry.
    QJsonArray readings;
    QStringList oldLines, peakLines;
    const auto number = [](const QJsonValue& value) {
        return value.isNull() ? QString("null") : QString::number(value.toDouble(), 'g', 17);
    };
    const auto attribution = [](const QJsonArray& missing) {
        QStringList reasons;
        for (const auto& value : missing) {
            const auto item = value.toObject();
            reasons.append(QString("%1: %2 (%3)")
                               .arg(item["field"].toString(),
                                    item["code"].toString(),
                                    item["reason"].toString()));
        }
        return reasons.isEmpty() ? QString{} : " [" + reasons.join("; ") + "]";
    };
    for (const auto& value : dies) {
        auto die = value.toObject();
        const auto id = die["die_id"].toString();
        if (!boundIds.remove(id))
            throw std::runtime_error("unknown or incorrectly bound die");
        const auto old = die["old_point"].toObject();
        const auto oldText =
            QString("%1 C -> %2 C; delta %3 K")
                .arg(number(old["left_C"]), number(old["right_C"]), number(old["delta_K"])) +
            attribution(old["missing"].toArray());
        const auto xyz = die["right_peak_xyz_um"].toArray();
        const auto position =
            die["right_peak_xyz_um"].isNull()
                ? QString("null")
                : QString("[%1,%2,%3]").arg(number(xyz[0]), number(xyz[1]), number(xyz[2]));
        const auto peakText = QString("%1 C at %2 um").arg(number(die["right_peak_C"]), position) +
                              (die["right_peak_C"].isNull() || die["right_peak_xyz_um"].isNull()
                                   ? attribution(die["missing"].toArray())
                                   : QString{});
        die["oldPoint"] = oldText;
        die["newPeak"] = peakText;
        readings.append(die); // retain per-die numeric/null values and missing reasons
        const auto prefix = dies.size() == 1 ? QString{} : id + ": ";
        oldLines.append(prefix + oldText);
        peakLines.append(prefix + peakText);
    }
    out["readbackDies"] = readings;
    out["oldPoint"] = oldLines.join("\n");
    out["newPeak"] = peakLines.join("\n");
    out["comparisonEvidence"] = input; // retain numeric types, units, purpose and missing reasons
    out["fieldChangeEvidence"] =
        QJsonObject{{"classes", QJsonArray{"LEGACY_INSUFFICIENT"}},
                    {"labels", QJsonArray{QString::fromUtf8("旧格式、六面证据不足")}}};
    out["fieldChangeLabels"] = QString::fromUtf8("旧格式、六面证据不足");
    out["eligible"] = false;
    out["missing"] = QJsonObject{{"insufficientEvidence", true}};
    return out;
}
QJsonObject readback(std::string_view bytes,
                     const QString& leftDesign,
                     const QString& rightDesign,
                     const QJsonObject& geometry,
                     std::string_view leftField,
                     std::string_view rightField) {
    auto model = readback(bytes, leftDesign, rightDesign, geometry);
    const auto changes = classify_fields(leftField, rightField);
    model["fieldChangeEvidence"] = changes;
    QStringList labels;
    for (const auto& label : changes["labels"].toArray())
        labels.append(label.toString());
    model["fieldChangeLabels"] = labels.join('\n');
    return model;
}
} // namespace spike
