#include "ReviewExcerpt.hpp"

#include <QJsonArray>
#include <QJsonValue>
#include <QString>
#include <set>

namespace chipcae::desktop::screen_compare_v1 {
namespace {

QJsonObject rejected(const QString& reason) {
    QJsonObject out;
    out.insert(QStringLiteral("accepted"), false);
    out.insert(QStringLiteral("reason"), reason);
    return out;
}

void copySideFields(const QJsonObject& side,
                    const QString& sideName,
                    QJsonObject& out,
                    std::set<QString>& missing) {
    static const char* const kFields[] = {"result_id", "version", "purpose", "source"};
    for (const char* field : kFields) {
        const QString key = QString::fromLatin1(field);
        const QJsonValue value = side.value(key);
        if (value.isString()) {
            out.insert(key, value.toString());
        } else {
            out.insert(key, QJsonValue(QJsonValue::Null));
            missing.insert(sideName + QLatin1Char('.') + key);
        }
    }
}

} // namespace

QJsonObject exportReviewExcerpt(const QJsonObject& model) {
    const QJsonValue schema = model.value(QStringLiteral("schema"));
    if (!schema.isString() || schema.toString() != QStringLiteral("screen_compare_view/1")) {
        return rejected(QStringLiteral("unsupported schema"));
    }
    if (!model.value(QStringLiteral("left")).isObject()) {
        return rejected(QStringLiteral("left must be an object"));
    }
    if (!model.value(QStringLiteral("right")).isObject()) {
        return rejected(QStringLiteral("right must be an object"));
    }
    if (!model.value(QStringLiteral("dies")).isArray()) {
        return rejected(QStringLiteral("dies must be an array"));
    }

    std::set<QString> missing;

    QJsonObject leftOut;
    copySideFields(
        model.value(QStringLiteral("left")).toObject(), QStringLiteral("left"), leftOut, missing);

    QJsonObject rightOut;
    copySideFields(model.value(QStringLiteral("right")).toObject(),
                   QStringLiteral("right"),
                   rightOut,
                   missing);

    QJsonArray diesOut;
    const QJsonArray diesIn = model.value(QStringLiteral("dies")).toArray();
    for (qsizetype i = 0; i < diesIn.size(); ++i) {
        const QJsonObject die = diesIn.at(i).isObject() ? diesIn.at(i).toObject() : QJsonObject();
        const QJsonValue idValue = die.value(QStringLiteral("die_id"));
        const QJsonValue sourcesValue = die.value(QStringLiteral("sources"));

        QJsonObject dieOut;
        QString label;
        if (idValue.isString()) {
            label = idValue.toString();
            dieOut.insert(QStringLiteral("die_id"), label);
        } else {
            label = QString::number(i);
            dieOut.insert(QStringLiteral("die_id"), QJsonValue(QJsonValue::Null));
            missing.insert(QStringLiteral("dies[") + label + QStringLiteral("].die_id"));
        }

        if (sourcesValue.isArray()) {
            dieOut.insert(QStringLiteral("sources"), sourcesValue.toArray());
        } else {
            dieOut.insert(QStringLiteral("sources"), QJsonArray());
        }
        if (!sourcesValue.isArray() || sourcesValue.toArray().isEmpty()) {
            missing.insert(QStringLiteral("dies[") + label + QStringLiteral("].sources"));
        }
        diesOut.append(dieOut);
    }

    const QJsonValue limit = model.value(QStringLiteral("temperatureLimit"));
    if (limit.isUndefined() || limit.isNull()) {
        missing.insert(QStringLiteral("temperatureLimit"));
    }

    const QJsonValue casesValue = model.value(QStringLiteral("cases"));
    if (casesValue.isArray()) {
        const QJsonArray cases = casesValue.toArray();
        for (qsizetype i = 0; i < cases.size(); ++i) {
            if (!cases.at(i).isObject()) {
                continue;
            }
            const QJsonObject entry = cases.at(i).toObject();
            const QString prefix =
                QStringLiteral("cases[") + QString::number(i) + QStringLiteral("].");
            const QJsonValue sameSide = entry.value(QStringLiteral("missingSameSide"));
            if (sameSide.isBool() && sameSide.toBool()) {
                missing.insert(prefix + QStringLiteral("missingSameSide"));
            }
            const QJsonValue insufficient = entry.value(QStringLiteral("insufficientEvidence"));
            if (insufficient.isBool() && insufficient.toBool()) {
                missing.insert(prefix + QStringLiteral("insufficientEvidence"));
            }
        }
    }

    QJsonArray missingOut;
    for (const QString& item : missing) {
        missingOut.append(item);
    }

    QJsonObject out;
    out.insert(QStringLiteral("accepted"), true);
    out.insert(QStringLiteral("schema"), QStringLiteral("screen_compare_excerpt/1"));
    out.insert(QStringLiteral("left"), leftOut);
    out.insert(QStringLiteral("right"), rightOut);
    out.insert(QStringLiteral("dies"), diesOut);
    out.insert(QStringLiteral("missing"), missingOut);
    out.insert(QStringLiteral("eligible"), false);
    out.insert(QStringLiteral("qualified"), false);
    return out;
}

} // namespace chipcae::desktop::screen_compare_v1
