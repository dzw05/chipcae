#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <screen_revision_editor/editor_v1.hpp>
namespace chipcae::desktop::editor_v1 {
namespace {
// Restricted synthetic snapshots contain one string key, so compact encoding
// equals JCS for these vectors. This is not a general product canonicalizer.
QByteArray canonical(const QJsonObject& snapshot) {
    return QJsonDocument(QJsonArray{"preview", "screen-c14n/1", snapshot})
        .toJson(QJsonDocument::Compact);
}
PortsV1 testPorts() {
    PortsV1 ports;
    ports.canonical_preview = canonical;
    ports.preview = [](const QJsonObject&) {};
    ports.submit = [](const QJsonObject&) {};
    ports.translate_event = [](QJsonObject event) {
        if (event["action"] == "preview_reply")
            event["preview_sha256"] = QString::fromLatin1(
                QCryptographicHash::hash(canonical(event["snapshot"].toObject()),
                                         QCryptographicHash::Sha256)
                    .toHex());
        return event;
    };
    return ports;
}
} // namespace
// Convenience constructor exists solely in this test translation unit.
RevisionEditorWidget::RevisionEditorWidget(const QJsonObject& initial)
    : RevisionEditorWidget(
          [&] {
              auto state = initial;
              state["checker_lock_sha256"] =
                  "a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769";
              return state;
          }(),
          testPorts()) {}
} // namespace chipcae::desktop::editor_v1
