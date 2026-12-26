#pragma once
#include "ProjectIdentityContext.hpp"

#include <memory>

namespace chipcae::desktop {
// Internal selection adapter. No task/design allocation or protocol wiring.
class IdentityBinding final {
public:
    static std::shared_ptr<const IdentityBinding> select(ProjectIdentityContext& context,
                                                         const QString& task,
                                                         const QString& parent,
                                                         const QString& openedSource);
    const QJsonObject& identity() const { return identity_; }
    const QString& sourcePath() const { return sourcePath_; }
    const QString& sourceHash() const { return sourceHash_; }
    bool valid() const;

private:
    IdentityBinding(QJsonObject identity, QString path, QString hash);
    QJsonObject identity_;
    QString sourcePath_, sourceHash_;
};
} // namespace chipcae::desktop
