#pragma once
#include <QJsonObject>
#include <QString>

namespace chipcae::desktop {
// Read-only UI context: opening an old project never creates identity records.
class ProjectIdentityContext {
public:
    bool open(const QString& projectDirectory);
    bool show(const QString& task, const QString& design);
    bool ready() const { return ready_; }
    const QJsonObject& snapshot() const { return snapshot_; }
    const QString& error() const { return error_; }

private:
    bool read(const QString& task = {}, const QString& design = {});
    QString directory_, error_;
    QJsonObject snapshot_;
    bool ready_ = false;
};
} // namespace chipcae::desktop
