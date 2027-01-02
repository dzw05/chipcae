#include <screen_revision_editor/editor_v1.hpp>
namespace chipcae::desktop::editor_v1 {
// Deliberately inert minimum link stub. No rules, solver, service or UI wiring.
RevisionEditorWidget::RevisionEditorWidget(const QJsonObject& initial) : initial_(initial) {}
void RevisionEditorWidget::dispatch(const QJsonObject&) {}
QJsonObject RevisionEditorWidget::observe() const {
    return initial_;
}
} // namespace chipcae::desktop::editor_v1
