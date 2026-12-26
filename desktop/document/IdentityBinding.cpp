#include "IdentityBinding.hpp"

#include "ProjectIdentityContext.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>

namespace chipcae::desktop {
namespace {
QString sourceHash(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file) || file.error() != QFileDevice::NoError)
        return {};
    return QString::fromLatin1(hash.result().toHex());
}
} // namespace
std::shared_ptr<const IdentityBinding::Snapshot> IdentityBinding::read(const QString& directory,
                                                                       const QString& task,
                                                                       const QString& design,
                                                                       const QString& source,
                                                                       int generation) {
    if (task.isEmpty() || design.isEmpty())
        return {};
    ProjectIdentityContext context;
    if (!context.open(directory) || !context.show(task, design))
        return {};
    const auto identity = context.snapshot();
    const auto hash = ::chipcae::desktop::sourceHash(source);
    if (hash.isEmpty() || identity.value("source_hash").toString() != hash)
        return {};
    return std::make_shared<const Snapshot>(Snapshot{directory, source, identity, generation});
}
editor_v1::PortsV1 IdentityBinding::ports(std::shared_ptr<const Snapshot> snapshot,
                                          std::function<Current()> current,
                                          Sink preview,
                                          Sink submit) {
    auto bind = [snapshot, current](Sink sink) {
        return [snapshot, current, sink](const QJsonObject& request) {
            if (!snapshot || !sink || !current)
                return;
            const auto selected = current();
            if (selected.generation != snapshot->generation ||
                selected.parent != snapshot->identity.value("design_parent_id"))
                return;
            const auto reread = read(snapshot->directory,
                                     snapshot->identity.value("task_id").toString(),
                                     snapshot->identity.value("design_id").toString(),
                                     snapshot->source,
                                     snapshot->generation);
            if (!reread || reread->identity != snapshot->identity)
                return;
            sink(request, snapshot->identity);
        };
    };
    editor_v1::PortsV1 ports;
    ports.preview = bind(std::move(preview));
    ports.submit = bind(std::move(submit));
    return ports;
}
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
    const auto hash = ::chipcae::desktop::sourceHash(path);
    if (hash.isEmpty())
        return {};
    return std::shared_ptr<const IdentityBinding>(new IdentityBinding(record, path, hash));
}
bool IdentityBinding::valid() const {
    return !sourceHash_.isEmpty() && ::chipcae::desktop::sourceHash(sourcePath_) == sourceHash_;
}
} // namespace chipcae::desktop
