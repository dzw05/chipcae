#pragma once
#include <QJsonObject>
#include <QWidget>

namespace chipcae::desktop::editor_v1 {
// Internal observation seam, not screen/1 fields. Events represent user actions or
// version-bound service events. Replace the RED stub with the real component later.
class RevisionEditorWidget : public QWidget {
public:
    explicit RevisionEditorWidget(const QJsonObject& initial);
    void dispatch(const QJsonObject& event);
    [[nodiscard]] QJsonObject observe() const;

private:
    QJsonObject initial_;
};
} // namespace chipcae::desktop::editor_v1
