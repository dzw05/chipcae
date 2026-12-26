#include "../IdentityBinding.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
using chipcae::desktop::IdentityBinding;
static void require(bool value) {
    if (!value)
        throw std::runtime_error("binding assertion failed");
}
static QByteArray tree(const QString& root) {
    QByteArray bytes;
    QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
    QStringList names;
    while (it.hasNext())
        names << it.next();
    names.sort();
    for (const auto& name : names) {
        QFile f(name);
        require(f.open(QIODevice::ReadOnly));
        bytes += name.toUtf8() + f.readAll();
    }
    return bytes;
}
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (argc > 1 && QString::fromLocal8Bit(argv[1]) == "--binding-reopen") {
        if (argc != 6)
            return 1;
        const auto reopened = IdentityBinding::read(QString::fromLocal8Bit(argv[2]),
                                                    QString::fromLocal8Bit(argv[3]),
                                                    QString::fromLocal8Bit(argv[4]),
                                                    QString::fromLocal8Bit(argv[5]),
                                                    7);
        if (!reopened)
            return 1;
        std::cout << QJsonDocument(reopened->identity).toJson(QJsonDocument::Compact).constData();
        return 0;
    }
    try {
        auto invoke = [&](QStringList args) {
            QProcess p;
            p.start(QString::fromLocal8Bit(argv[1]), args);
            require(p.waitForFinished() && p.exitCode() == 0);
            return QJsonDocument::fromJson(p.readAllStandardOutput()).object();
        };
        QTemporaryDir dir;
        require(dir.isValid());
        const auto root = dir.path();
        QFile source(root + "/source");
        require(source.open(QIODevice::WriteOnly));
        source.write("test input bytes");
        source.close();
        // 测试输入，非生产业务来源。身份全部由真实 identity 库分配并回读。
        const auto pid = invoke({"init", root})["project_id"].toString();
        QJsonObject framework;
        for (auto k : {"bc", "materials", "mesh", "monitors"})
            framework[k] = QString(64, 'a');
        QJsonObject key{{"project_id", pid},
                        {"analysis_type", "test"},
                        {"research_purpose", "test only"},
                        {"comparison_framework", framework}};
        const auto task =
            invoke(
                {"new-task",
                 root,
                 QString::fromUtf8(QJsonDocument(key).toJson(QJsonDocument::Compact))})["task_id"]
                .toString();
        auto hash = QString::fromLatin1(
            QCryptographicHash::hash("test input bytes", QCryptographicHash::Sha256).toHex());
        const auto allocated = invoke({"new-design", root, task, hash});
        const auto design = allocated["design_id"].toString();
        const auto identity = invoke({"show", root, task, design});
        auto snapshot = IdentityBinding::read(root, task, design, source.fileName(), 7);
        require(bool(snapshot));
        IdentityBinding::Current current{7, identity["design_parent_id"]};
        QList<QJsonObject> previews, submits;
        auto ports = IdentityBinding::ports(
            snapshot,
            [&] { return current; },
            [&](const QJsonObject& request, const QJsonObject& o) {
                require(request.isEmpty());
                previews << o;
            },
            [&](const QJsonObject& request, const QJsonObject& o) {
                require(request.isEmpty());
                submits << o;
            });
        auto send = [&] {
            require(bool(ports.preview) && bool(ports.submit));
            ports.preview({});
            ports.submit({});
        };
        const QString mode = QString::fromLocal8Bit(argv[2]);
        if (mode == "same" || mode == "reopen") {
            send();
            send();
            require(previews.size() == 2 && submits.size() == 2);
            require(previews[0] == submits[0] && previews[0] == previews[1]);
            const auto bytes = QJsonDocument(previews[0]).toJson(QJsonDocument::Compact);
            require(bytes == QJsonDocument(submits[0]).toJson(QJsonDocument::Compact));
            require(bytes == QJsonDocument(previews[1]).toJson(QJsonDocument::Compact));
            for (auto k : {"project_id", "task_id", "design_id", "source_hash"})
                require(previews[0][k] == identity[k]);
            if (mode == "reopen") {
                QProcess child;
                child.start(QCoreApplication::applicationFilePath(),
                            {"--binding-reopen", root, task, design, source.fileName()});
                require(child.waitForFinished() && child.exitCode() == 0);
                const auto reopened =
                    QJsonDocument::fromJson(child.readAllStandardOutput()).object();
                require(reopened == identity);
            }
        } else if (mode == "failclosed") {
            auto empty = IdentityBinding::ports(
                {},
                [&] { return current; },
                [&](const QJsonObject& request, const QJsonObject& o) {
                    require(request.isEmpty());
                    previews << o;
                },
                [&](const QJsonObject& request, const QJsonObject& o) {
                    require(request.isEmpty());
                    submits << o;
                });
            require(bool(empty.preview) && bool(empty.submit));
            empty.preview({});
            empty.submit({});
            require(previews.isEmpty() && submits.isEmpty());
            const auto path = root + "/.chipcae/identity/designs/" + design + ".json";
            QFile f(path);
            require(f.open(QIODevice::WriteOnly));
            f.write("corrupt");
            f.close();
            auto before = tree(root);
            send();
            require(previews.isEmpty() && submits.isEmpty());
            require(tree(root) == before);
            require(!IdentityBinding::read(root, task, design, source.fileName(), 7));
            require(f.remove());
            before = tree(root);
            send();
            require(previews.isEmpty() && submits.isEmpty());
            require(tree(root) == before);
        } else if (mode == "stale") {
            current.generation = 8;
            send();
            require(previews.isEmpty() && submits.isEmpty());
            current.generation = 7;
            current.parent = design;
            send();
            require(previews.isEmpty() && submits.isEmpty());
            current.parent = identity["design_parent_id"];
            require(source.open(QIODevice::WriteOnly));
            source.write("changed bytes");
            source.close();
            send();
            require(previews.isEmpty() && submits.isEmpty());
        }
        std::cout << mode.toStdString() << ": PASS real identity/files\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
