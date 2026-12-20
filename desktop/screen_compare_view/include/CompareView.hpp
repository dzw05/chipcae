#pragma once
#include <QJsonObject>
#include <QWidget>
class vtkMapper;
class vtkScalarBarActor;
namespace chipcae::desktop::screen_compare_v1 {
struct ValidationResult {
    bool accepted = false;
    QString path;
    QString reason = "compare component not implemented";
};
class CompareViewPort {
public:
    virtual ~CompareViewPort() = default;
    virtual void locate(const QJsonObject&) = 0;
};
// TEST-FIRST compile scaffold only. No display, validation, or rendering implementation.
class CompareView : public QWidget {
public:
    CompareView(CompareViewPort&, CompareViewPort&) {}
    ValidationResult setModel(const QJsonObject&) { return {}; }
    void locate(const QJsonObject&) {}
    void selectBaseline(const QString&) {}
    QJsonObject snapshot() const { return {}; }
    vtkMapper* mapper(bool) const { return nullptr; }
    vtkScalarBarActor* scalarBar(bool) const { return nullptr; }
};
} // namespace chipcae::desktop::screen_compare_v1
