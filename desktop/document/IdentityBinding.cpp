#include "IdentityBinding.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>

namespace chipcae::desktop {
namespace {
QString digest(const QString& path) {
    QFile source(path);
    if (!source.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&source) || source.error() != QFileDevice::NoError)
        return {};
    return QString::fromLatin1(hash.result().toHex());
}
} // namespace
IdentityBinding::IdentityBinding(QJsonObject identity, QString path, QString hash)
    : identity_(std::move(identity)), sourcePath_(std::move(path)), sourceHash_(std::move(hash)) {}
std::shared_ptr<const IdentityBinding> IdentityBinding::select(ProjectIdentityContext& context,
                                                               const QString& task,
                                                               const QString& parent,
                                                               const QString& openedSource) {
    // Empty means no explicit selection, never the first or most recent record.
    if (task.isEmpty() || parent.isEmpty() || openedSource.isEmpty() || !context.ready() ||
        !context.show(task, parent))
        return {};
    const auto record = context.snapshot();
    if (record.value("project_id").toString().isEmpty() ||
        record.value("task_id").toString() != task ||
        record.value("design_id").toString() != parent)
        return {};
    // Seal the original absolute path, not a save-as case path or a symlink target.
    const auto path = QFileInfo(openedSource).absoluteFilePath();
    const auto hash = digest(path);
    if (hash.isEmpty())
        return {};
    return std::shared_ptr<const IdentityBinding>(new IdentityBinding(record, path, hash));
}
bool IdentityBinding::valid() const {
    return !sourceHash_.isEmpty() && digest(sourcePath_) == sourceHash_;
}
} // namespace chipcae::desktop
