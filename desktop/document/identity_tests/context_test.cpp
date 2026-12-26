#include "../ProjectIdentityContext.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <iostream>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir project;
    chipcae::desktop::ProjectIdentityContext context;
    if (context.open(project.path()) || context.ready() ||
        QDir(project.path()).exists(".chipcae")) {
        std::cerr << "missing identity must block without init\n";
        return 1;
    }

    auto invoke = [&](QStringList args) {
        QProcess child;
        child.start(QString::fromLocal8Bit(argv[1]), args);
        if (!child.waitForFinished() || child.exitCode() != 0)
            return QJsonObject{};
        return QJsonDocument::fromJson(child.readAllStandardOutput()).object();
    };
    const auto root = project.path();
    const auto pid = invoke({"init", root}).value("project_id").toString();
    if (pid.isEmpty() || !context.open(root))
        return 2;
    QJsonObject framework;
    for (const auto* key : {"bc", "materials", "mesh", "monitors"})
        framework[key] = QString(64, 'a');
    const QJsonObject key{{"project_id", pid},
                          {"analysis_type", "synthetic"},
                          {"comparison_framework", framework},
                          {"research_purpose", "prevalidation only"}};
    const auto task = invoke({"new-task",
                              root,
                              QString::fromUtf8(QJsonDocument(key).toJson(QJsonDocument::Compact))})
                          .value("task_id")
                          .toString();
    const auto first = invoke({"new-design", root, task, QString(64, 'a')});
    const auto design = first.value("design_id").toString();
    if (task.isEmpty() || design.isEmpty() || !context.show(task, design) ||
        context.snapshot() != first)
        return 3;
    const auto before = QDir(root + "/.chipcae/identity/designs").entryList(QDir::Files);
    if (!context.show(task, design) || !context.show(task, design) ||
        QDir(root + "/.chipcae/identity/designs").entryList(QDir::Files) != before)
        return 4;
    const auto second = invoke({"new-design", root, task, QString(64, 'b'), design});
    if (second.value("design_parent_id").toString() != design)
        return 5;
    chipcae::desktop::ProjectIdentityContext reopened;
    if (!reopened.open(root) || !reopened.show(task, design) || reopened.snapshot() != first)
        return 6;
    if (!QFile::remove(root + "/.chipcae/identity/designs/" + design + ".json") ||
        reopened.show(task, design) || reopened.ready() || !reopened.snapshot().isEmpty())
        return 7;
    std::cout << "real files: open/show/repeated show/parent/reopen/missing block passed\n";
    return 0;
}
