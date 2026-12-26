#include "../src/identity.hpp"

#include <QApplication>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <iostream>
#include <unistd.h>
using namespace chipcae::desktop::editor_v1;
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    // Synthetic prevalidation only; never publish generated identities.
    // Internal business-key shape; product-manager candidate, pending Zhiwei ruling.
    const QJsonObject task{
        {"analysis_type", "synthetic-thermal"},
        {"comparison_framework",
         QJsonObject{{"bc_sha256", QString(64, 'a')},
                     {"materials_sha256", QString(64, 'b')},
                     {"mesh_sha256", QString(64, 'c')},
                     {"monitors_sha256", QString(64, 'd')}}},
        {"research_purpose", "synthetic prevalidation confirmed by fixture author"}};
    if (argc == 3) {
        auto ids = identity::read(argv[2], task, "synthetic-source");
        if (ids.isEmpty())
            return 1;
        std::cout << QJsonDocument(ids).toJson(QJsonDocument::Compact).constData();
        return 0;
    }
    QTemporaryDir dir;
    int failures = 0;
    auto check = [&](bool ok, const char* message) {
        if (!ok) {
            ++failures;
            std::cerr << "FAIL " << message << '\n';
        }
    };
    check(identity::create(dir.path(), task, "synthetic-source"), "allocate real persistent IDs");
    auto ids = identity::read(dir.path(), task, "synthetic-source");
    check(ids.size() == 3, "read three identities");
    check(!identity::create(dir.path(), task, "synthetic-source"), "duplicate allocation refused");
    QProcess child;
    child.start(app.applicationFilePath(), {"reopen", dir.path()});
    child.waitForFinished();
    check(child.exitCode() == 0 &&
              child.readAllStandardOutput() == QJsonDocument(ids).toJson(QJsonDocument::Compact),
          "new process reads identical IDs");
    check(
        identity::read(dir.path(), QJsonObject{{"different", true}}, "synthetic-source").isEmpty(),
        "task binding checked");
    check(identity::create(dir.path(), task, "synthetic-source-2"),
          "design change allocates new version");
    auto second = identity::read(dir.path(), task, "synthetic-source-2");
    check(!ids.isEmpty() && ids["project_id"] == second["project_id"] &&
              ids["task_id"] == second["task_id"] && ids["design_id"] != second["design_id"],
          "design variables retain task identity");
    auto changedTask = task;
    auto framework = task["comparison_framework"].toObject();
    framework["bc_sha256"] = QString(64, 'e');
    changedTask["comparison_framework"] = framework;
    check(identity::create(dir.path(), changedTask, "synthetic-source"),
          "changed BC allocates task");
    auto third = identity::read(dir.path(), changedTask, "synthetic-source");
    check(!ids.isEmpty() && ids["project_id"] == third["project_id"] &&
              ids["task_id"] != third["task_id"],
          "BC belongs to different task");
    for (const auto& key : task.keys()) {
        QTemporaryDir missing;
        auto incomplete = task;
        incomplete.remove(key);
        check(!identity::create(missing.path(), incomplete, "synthetic-source"),
              "missing business key refused");
    }
    auto file = dir.path() + "/.chipcae/identity/project.json";
    QFile::remove(file);
    check(identity::read(dir.path(), task, "synthetic-source").isEmpty(),
          "deleted file fails closed");
    check(!identity::create(dir.path(), task, "synthetic-source"),
          "missing file never regenerated");
    symlink("/dev/null", file.toUtf8().constData());
    check(identity::read(dir.path(), task, "synthetic-source").isEmpty(), "symlink refused");
    return failures ? 1 : 0;
}
