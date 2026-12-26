#include "../../identity/src/identity.hpp"
#include "../IdentityBinding.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>
#include <type_traits>
using namespace chipcae::desktop;
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    // 测试输入，非生产业务来源：真实 identity 库在临时目录分配。
    QTemporaryDir dir;
    auto run = [&](std::vector<std::string> args) {
        return QJsonDocument::fromJson(QByteArray::fromStdString(chipcae::identity::run(args)))
            .object();
    };
    auto check = [](bool ok, const char* message) {
        if (!ok) {
            std::cerr << message << '\n';
            std::exit(1);
        }
    };
    const auto root = dir.path().toStdString();
    const auto pid = run({"init", root})["project_id"].toString();
    QJsonObject hashes;
    for (auto key : {"bc", "materials", "mesh", "monitors"})
        hashes[key] = QString(64, 'a');
    QJsonObject key{{"project_id", pid},
                    {"analysis_type", "test-only"},
                    {"research_purpose", "测试输入，非生产业务来源"},
                    {"comparison_framework", hashes}};
    auto task = run({"new-task",
                     root,
                     QJsonDocument(key).toJson(QJsonDocument::Compact).toStdString()})["task_id"]
                    .toString();
    const QByteArray bytes("test source\0original", 20);
    const auto digest =
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    auto parent =
        run({"new-design", root, task.toStdString(), digest.toStdString()})["design_id"].toString();
    key["research_purpose"] = "other test task";
    auto other = run({"new-task",
                      root,
                      QJsonDocument(key).toJson(QJsonDocument::Compact).toStdString()})["task_id"]
                     .toString();
    const auto source = dir.filePath("original.bin");
    QFile file(source);
    check(file.open(QIODevice::WriteOnly), "source open");
    check(file.write(bytes) == bytes.size(), "source write");
    file.close();
    ProjectIdentityContext context;
    check(context.open(dir.path()), "context open");
    auto binding = IdentityBinding::select(context, task, parent, source);
    check(bool(binding), "explicit selection must produce snapshot");
    static_assert(std::is_const_v<std::remove_reference_t<decltype(*binding)>>);
    const std::string mode = argc > 1 ? argv[1] : "selection";
    if (mode == "selection") {
        check(context.show(task, parent), "show");
        check(binding->identity() == context.snapshot(), "three IDs differ from show");
        check(!IdentityBinding::select(context, {}, {}, source), "empty selection");
        check(!IdentityBinding::select(context, task, "missing", source), "missing parent");
        check(!IdentityBinding::select(context, other, parent, source), "cross task");
        check(!IdentityBinding::select(context, "missing", parent, source), "missing task");
    } else if (mode == "source") {
        check(binding->sourceHash() == digest && binding->valid(), "actual byte digest");
        QFile saved(dir.filePath("saved.case"));
        check(saved.open(QIODevice::WriteOnly), "save case");
        saved.write("different case bytes");
        saved.close();
        check(binding->sourcePath() == source && binding->sourceHash() == digest &&
                  binding->valid(),
              "save-as changed source");
        check(file.open(QIODevice::WriteOnly), "reopen source");
        file.write("changed");
        file.close();
        check(!binding->valid(), "changed source accepted");
    } else {
        auto captured = [binding] { return binding->identity(); };
        check(!context.show(other, parent), "context rejection");
        check(captured()["design_id"].toString() == parent, "snapshot mutated");
    }
    std::cout << mode << " passed\n";
}
