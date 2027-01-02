#pragma once
#include <QJsonObject>
#include <QMap>
#include <QWidget>
#include <functional>

namespace chipcae::desktop::editor_v1 {
// Versioned binding ports. Canonicalize must implement screen-c14n/1 (RFC 8785).
// No default production canonicalizer or service is installed.
struct PortsV1 {
    std::function<QByteArray(const QJsonObject&)> canonical_preview;
    std::function<void(const QJsonObject&)> preview, submit;
    // Synthetic event translation is supplied only by the test-linked constructor.
    std::function<QJsonObject(const QJsonObject&)> translate_event;
};
class RevisionEditorWidget : public QWidget {
public:
    // Defined by tests/test_ports.cpp only; production must supply PortsV1.
    explicit RevisionEditorWidget(const QJsonObject& initial);
    RevisionEditorWidget(const QJsonObject& initial, PortsV1 ports);
    void dispatch(const QJsonObject& event);
    [[nodiscard]] QJsonObject observe() const;

private:
    PortsV1 ports_;
    QJsonObject initial_, state_, candidate_, preview_;
    QString raw_, preview_request_, submit_request_;
    QString checker_lock_;
    QMap<QString, QJsonObject> submissions_;
    QMap<QString, int> submission_generations_;
    int generation_ = 1;
    bool valid_ = true;
    void invalidate();
    void apply(const QJsonObject& edit);
};
} // namespace chipcae::desktop::editor_v1
