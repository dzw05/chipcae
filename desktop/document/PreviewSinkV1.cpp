#include "PreviewSinkV1.hpp"

namespace chipcae::desktop::preview_sink_v1 {
// RED stub: naive pass-through, as an unmapped sink would behave today.
QJsonObject previewCommand(const QJsonObject& request, const QJsonObject&) { return request; }
QJsonObject previewReply(const QJsonObject& ledgerReply, const QJsonObject&) { return ledgerReply; }
QJsonObject submitCommand(const QJsonObject& request, const QJsonObject&) { return request; }
} // namespace chipcae::desktop::preview_sink_v1
