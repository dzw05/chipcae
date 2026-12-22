#pragma once
#include <QJsonObject>
#include <QWidget>
#include <memory>
class vtkDataSet;
class vtkMapper;
class vtkScalarBarActor;
namespace chipcae::desktop::screen_compare_v1 {
struct ValidationResult {
    bool accepted = false;
    QString path;
    QString reason;
};
class CompareViewPort {
public:
    virtual ~CompareViewPort() = default;
    virtual void locate(const QJsonObject&) = 0;
};
class CompareView : public QWidget {
public:
    CompareView(CompareViewPort&, CompareViewPort&);
    ~CompareView() override;
    ValidationResult setModel(const QJsonObject&);
    ValidationResult bindField(bool right, const QString& resultId, vtkDataSet* field);
    void locate(const QJsonObject&);
    void selectBaseline(const QString&);
    QJsonObject snapshot() const;
    vtkMapper* mapper(bool) const;
    vtkScalarBarActor* scalarBar(bool) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace chipcae::desktop::screen_compare_v1
