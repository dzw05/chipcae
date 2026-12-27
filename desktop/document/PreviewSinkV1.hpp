#pragma once
#include <QJsonObject>

namespace chipcae::desktop::preview_sink_v1 {
// Pure field mapping between the frozen editor ports (editor_v1.cpp:182-211) and the
// screen ledger protocol (jobmgr/screen_ledger/ledger.cpp:556-558, 609-616 @ed548f16).
// No I/O, no identity allocation. `context` is the sealed identity captured by
// IdentityBinding; it is the only source of ledger context fields, so preview and submit
// carry byte-identical context. Every function returns an empty object to fail closed.

// editor preview request {request_id, generation, case} -> ledger {op:"preview", ...}.
QJsonObject previewCommand(const QJsonObject& request, const QJsonObject& context);
// ledger preview reply {preview_snapshot, preview_sha256, ...} -> editor preview_reply
// event {action, request_id, generation, snapshot, preview_sha256}; request is the
// editor preview request the reply answers.
QJsonObject previewReply(const QJsonObject& ledgerReply, const QJsonObject& request);
// editor submit {request_id, snapshot, preview_sha256, case} -> ledger {op:"submit", ...}
// without the editor-only snapshot key.
QJsonObject submitCommand(const QJsonObject& request, const QJsonObject& context);
} // namespace chipcae::desktop::preview_sink_v1
