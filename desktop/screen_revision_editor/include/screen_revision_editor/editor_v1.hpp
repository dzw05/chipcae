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
    QJsonObject initial_, state_, candidate_, preview_;
    QString raw_, preview_request_, submit_request_;
    int generation_ = 1;
    bool valid_ = true;
    void invalidate();
    void apply(const QJsonObject& edit);
};
} // namespace chipcae::desktop::editor_v1
