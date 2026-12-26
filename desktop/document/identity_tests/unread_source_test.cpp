#include "../../identity/src/identity.hpp"
#include "../IdentityBinding.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>

using namespace chipcae::desktop;

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    int failures = 0;
    auto check = [&](bool ok, const char* message) {
        if (!ok) {
            std::cerr << "ASSERTION FAILED: " << message << '\n';
            ++failures;
        }
        return ok;
    };
    // 测试输入，非生产业务来源：所有记录和原件均在临时目录内生成。
    QTemporaryDir dir;
    if (!check(dir.isValid(), "temporary directory"))
        return 1;
    auto run = [&](std::vector<std::string> args) {
        return QJsonDocument::fromJson(QByteArray::fromStdString(chipcae::identity::run(args)))
            .object();
    };
    const auto root = dir.path().toStdString();
    const auto pid = run({"init", root})["project_id"].toString();
    QJsonObject hashes;
    for (auto key : {"bc", "materials", "mesh", "monitors"})
        hashes[key] = QString(64, 'a');
    const QJsonObject key{{"project_id", pid},
                          {"analysis_type", "test-only"},
                          {"research_purpose", "测试输入，非生产业务来源"},
                          {"comparison_framework", hashes}};
    const auto task =
        run({"new-task",
             root,
             QJsonDocument(key).toJson(QJsonDocument::Compact).toStdString()})["task_id"]
            .toString();
    const QByteArray bytes("synthetic unread source");
    const auto digest =
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    const auto parent =
        run({"new-design", root, task.toStdString(), digest.toStdString()})["design_id"].toString();
    ProjectIdentityContext context;
    if (!check(!task.isEmpty() && !parent.isEmpty() && context.open(dir.path()),
               "identity fixture setup"))
        return 1;
    for (const bool permissions : {false, true}) {
        const auto source =
            dir.filePath(permissions ? "chmod-original.bin" : "deleted-original.bin");
        QFile file(source);
        if (!check(file.open(QIODevice::WriteOnly), "original open"))
            return 1;
        if (!check(file.write(bytes) == bytes.size(), "original write"))
            return 1;
        file.close();
        const auto binding = IdentityBinding::select(context, task, parent, source);
        if (!check(bool(binding) && binding->valid(), "readable original baseline"))
            return 1;
        if (permissions) {
            if (!check(file.setPermissions(QFileDevice::Permissions{}), "chmod 000"))
                return 1;
            QFile probe(source);
            if (probe.open(QIODevice::ReadOnly)) {
                std::cout << "chmod 000 ineffective: original still readable; "
                             "using directory replacement for real read failure\n";
                probe.close();
                if (!check(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
                               file.remove() && QDir().mkdir(source),
                           "replace readable chmod 000 original with directory"))
                    return 1;
                QFile directoryProbe(source);
                const bool opened = directoryProbe.open(QIODevice::ReadOnly);
                if (opened)
                    directoryProbe.readAll();
                if (!check(!opened || directoryProbe.error() != QFileDevice::NoError,
                           "directory must actually fail reading"))
                    return 1;
            } else {
                std::cout << "chmod 000 effective: original open rejected\n";
            }
        } else if (!check(file.remove() && !QFile::exists(source), "delete original")) {
            return 1;
        }
        check(!binding->valid(),
              permissions ? "unreadable original valid() accepted"
                          : "deleted original valid() accepted");
        check(!IdentityBinding::select(context, task, parent, source),
              permissions ? "unreadable original select accepted"
                          : "deleted original select accepted");
        if (permissions && QFile::exists(source) && !QFileInfo(source).isDir())
            check(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner),
                  "restore original permissions for cleanup");
    }
    std::cout << "unread source assertions: failures=" << failures << '\n';
    return failures ? 1 : 0;
}
