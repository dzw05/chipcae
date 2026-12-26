#include "IdentityBinding.hpp"

#include "ProjectIdentityContext.hpp"

#include <QCryptographicHash>
#include <QFile>

namespace chipcae::desktop {
namespace {
QString sourceHash(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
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
    const auto hash = sourceHash(source);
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
} // namespace chipcae::desktop
