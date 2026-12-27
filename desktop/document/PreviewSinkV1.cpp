#include "PreviewSinkV1.hpp"

namespace chipcae::desktop::preview_sink_v1 {
namespace {
// Keys the ledger strips before comparing contexts (ledger.cpp:610-611 @ed548f16).
constexpr const char* kProtocol[] = {"op", "request_id", "case", "preview_sha256"};

bool usableContext(const QJsonObject& context) {
    for (const auto* k : {"project_id", "task_id"})
        if (!context.value(k).isString() || context.value(k).toString().isEmpty())
            return false;
    for (const auto* k : kProtocol)
        if (context.contains(k))
            return false;
    return true;
}
bool nonEmptyString(const QJsonObject& o, const char* k) {
    return o.value(k).isString() && !o.value(k).toString().isEmpty();
}
// Context fields come only from the sealed context; request fields never override them.
QJsonObject command(const char* op, const QJsonObject& request, const QJsonObject& context) {
    QJsonObject out = context;
    out["op"] = QString::fromLatin1(op);
    out["request_id"] = request.value("request_id");
    out["case"] = request.value("case");
    return out;
}
} // namespace

QJsonObject previewCommand(const QJsonObject& request, const QJsonObject& context) {
    if (!usableContext(context) || !nonEmptyString(request, "request_id") ||
        !request.value("case").isObject())
        return {};
    // "generation" is editor-local; it would break context equality at submit (:614).
    return command("preview", request, context);
}

QJsonObject previewReply(const QJsonObject& ledgerReply, const QJsonObject& request) {
    if (!nonEmptyString(request, "request_id") || !request.value("generation").isDouble() ||
        !ledgerReply.value("preview_snapshot").isObject() ||
        !nonEmptyString(ledgerReply, "preview_sha256"))
        return {};
    return QJsonObject{{"action", "preview_reply"},
                       {"request_id", request.value("request_id")},
                       {"generation", request.value("generation")},
                       {"snapshot", ledgerReply.value("preview_snapshot")},
                       {"preview_sha256", ledgerReply.value("preview_sha256")}};
}

QJsonObject submitCommand(const QJsonObject& request, const QJsonObject& context) {
    if (!usableContext(context) || !nonEmptyString(request, "request_id") ||
        !nonEmptyString(request, "preview_sha256") || !request.value("case").isObject())
        return {};
    // The editor-only "snapshot" key is dropped; the ledger resolves the sealed snapshot by
    // preview_sha256 (:608-611) and would otherwise see a differing context (:614).
    auto out = command("submit", request, context);
    out["preview_sha256"] = request.value("preview_sha256");
    return out;
}
} // namespace chipcae::desktop::preview_sink_v1
