#include "AssemblyImport.hpp"
#include "CaseTreeModel.hpp"
#include "CaseTreeView.hpp"
#include "DesktopConfig.hpp"
#include "ImportController.hpp"
#include "LocalJobService.hpp"
#include "MainWindow.hpp"
#include "PreviewController.hpp"
#include "ResidualChart.hpp"
#include "ResultControls.hpp"
#include "ResultView.hpp"
#include "RunMonitor.hpp"
#include "SchemaForm.hpp"
#include "StackEditor.hpp"
#include "SubmitDialog.hpp"
#include "chipcae/io/event_log.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSpinBox>
#include <QStatusBar>
#include <QStringList>
#include <QSurfaceFormat>
#include <QTableView>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QVTKOpenGLNativeWidget.h>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vtkDataObject.h>
using namespace chipcae::desktop;
namespace {
// Inject a stale reference without exposing test-only setters in MainWindow's API.
template <typename Tag, typename Tag::Type Member>
struct PrivateMemberAccess {
    friend typename Tag::Type member(Tag) { return Member; }
};
struct RunIdMember {
    using Type = QString MainWindow::*;
    friend Type member(RunIdMember);
};
template struct PrivateMemberAccess<RunIdMember, &MainWindow::runId_>;

void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
void write(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    check(f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size(), "fixture write");
}
// These fixtures exercise the window's locator inputs, not the process environment.
QString
schemaFixture(const QTemporaryDir& temp, const QString& relative, const QByteArray& schema = "{}") {
    check(temp.isValid(), "schema temporary directory");
    const auto directory = temp.filePath(relative);
    check(QDir().mkpath(directory), "schema fixture directory");
    write(directory + "/case-1.0.schema.json", schema);
    return directory;
}
void checkSchemaHit(const MainWindow& window,
                    const QString& expectedDirectory,
                    const QStringList& args,
                    const QProcessEnvironment& env,
                    const QString& executableDir = {},
                    const QString& fallback = {}) {
    const auto expected = QFileInfo(expectedDirectory).canonicalFilePath();
    check(!expected.isEmpty(), "expected schema fixture has a canonical directory");
    check(window.schemaDirectory() == expected,
          "window must use expected canonical schema directory");
    check(window.schemaDirectory() ==
              DesktopConfig::locateSchemaDir(args, env, executableDir, fallback),
          "window must preserve locator result exactly");
}
void checkSchemaError(const QStringList& args,
                      const QProcessEnvironment& env,
                      const QString& fallback,
                      const QString& overrideName) {
    bool locatorThrew = false, windowThrew = false;
    QByteArray locatorError, windowError;
    try {
        DesktopConfig::locateSchemaDir(args, env, {}, fallback);
    } catch (const std::runtime_error& error) {
        locatorThrew = true;
        locatorError = error.what();
    }
    try {
        MainWindow window(args, env, {}, fallback);
    } catch (const std::runtime_error& error) {
        windowThrew = true;
        windowError = error.what();
    }
    // Keep assertions outside the catches so a failed check cannot masquerade as rejection.
    check(locatorThrew, "invalid fixture must be rejected by locator");
    check(windowThrew, "window must propagate invalid schema override instead of falling back");
    check(windowError == locatorError, "window must preserve complete locator error bytes");
    check(QString::fromUtf8(windowError).contains(overrideName),
          "schema error must identify the invalid override");
}
QByteArray read(const QString& path) {
    QFile f(path);
    check(f.open(QIODevice::ReadOnly), "fixture read");
    return f.readAll();
}
bool waitFor(const std::function<bool()>& predicate, int timeout = 10000) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < timeout) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return predicate();
}
struct MonitorLogFixture {
    QTemporaryDir temp;
    const QString eventFile = "window-events.caelog";
    const QByteArray fullText = "level=-7 rank=1 negative\nlevel=0 rank=2 MiXeD 日志\n"
                                "[diag] malformed complete control.jsonl line";
    const QByteArray filteredText =
        "level=0 rank=2 MiXeD 日志\n[diag] malformed complete control.jsonl line";
    MonitorLogPanel independent;

    MonitorLogFixture() {
        check(temp.isValid(), "monitor temporary directory");
        {
            chipcae::io::EventLogWriter writer(temp.filePath(eventFile).toStdString());
            chipcae::io::KernelHello hello;
            hello.run_id = "window-monitor";
            writer.append({1, 123, hello});
            writer.append({2, 123, chipcae::io::LogLine{-7, 1, "negative", "", 0}});
            writer.append({3, 123, chipcae::io::LogLine{0, 2, "MiXeD 日志", "", 0}});
        }
        write(temp.filePath("control.jsonl"), "{}\n");
        RunMonitor model(temp.path(), EventFormat::LegacyCaelog1, eventFile);
        model.poll();
        independent.setEntries(model.logEntries());
        check(independent.displayedText().toUtf8() == fullText,
              "fixture has both complete log lines and the lowercase diagnostic prefix");
    }

    void start(MainWindow& window, const QString& runId = {}) const {
        window.monitorRun(temp.path(), EventFormat::LegacyCaelog1, nullptr, runId, eventFile);
        check(waitFor([&] { return window.monitorStatusText().contains(eventFile); }),
              "monitor status updates after polling the configured event file");
    }
};
MonitorLogPanel* monitorPanel(MainWindow& window) {
    auto* logs = window.monitorLogPanel();
    check(logs != nullptr,
          "monitorRun must expose a MonitorLogPanel instead of a plain QPlainTextEdit");
    return logs;
}
QDockWidget* monitorLogDock(MainWindow& window, MonitorLogPanel* logs) {
    for (auto* dock : window.findChildren<QDockWidget*>())
        for (auto* object : dock->findChildren<QObject*>())
            // MonitorLogPanel has no Q_OBJECT; qobject_cast cannot check this subclass.
            if (auto* panel = dynamic_cast<MonitorLogPanel*>(object); panel && panel == logs)
                return dock;
    throw std::runtime_error("monitor getter must return the real MonitorLogPanel in its dock");
}
QComboBox* monitorLevelFilter(QDockWidget* dock) {
    const auto filters = dock->findChildren<QComboBox*>("monitorLogLevelFilter");
    check(filters.size() == 1 && filters.first()->count() == 2,
          "monitor dock offers all levels and minimum level zero in one filter control");
    return filters.first();
}
void checkMonitorText(const MonitorLogPanel& logs,
                      std::optional<int> level,
                      const QByteArray& expected) {
    check(logs.minimumLevel() == level, "window log panel preserves the requested level filter");
    check(logs.displayedText().toUtf8() == expected,
          "window log text matches the independent panel byte for byte");
}
void waitForMonitorPolls() {
    QElapsedTimer elapsed;
    elapsed.start();
    // An immediately true predicate would not exercise the 250 ms polling timer.
    check(waitFor([&] { return elapsed.elapsed() >= 650; }, 2000),
          "event loop runs across at least two monitor polling periods");
}

void copyTree(const QString& from, const QString& to) {
    check(QDir().mkpath(to), "fixture directory");
    for (const auto& entry : QDir(from).entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries)) {
        auto target = to + '/' + entry.fileName();
        if (entry.isDir())
            copyTree(entry.absoluteFilePath(), target);
        else
            check(QFile::copy(entry.absoluteFilePath(), target), "copy result fixture");
    }
}
QJsonObject profile() {
    return {{"schema", "chipcae.run_profile/1.0"},
            {"ranks", 1},
            {"backend", "cpu"},
            {"gpus", 0},
            {"threads_per_rank", 1},
            {"launcher", "direct"}};
}
QStringList runDirectories(const QString& root) {
    QStringList result;
    QDirIterator it(root, {"job.pb"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext())
        result << QFileInfo(it.next()).absolutePath();
    return result;
}
// PNG chunk parser: compare raw UTF-8 bytes, never pixels or OCR.
void checkWatermark(const QString& file, const QByteArray& expected) {
    auto bytes = read(file);
    check(bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a")), "PNG signature");
    bool found = false;
    for (qsizetype pos = 8; pos + 12 <= bytes.size();) {
        quint32 length = 0;
        for (int i = 0; i < 4; ++i)
            length = (length << 8) | static_cast<unsigned char>(bytes[pos + i]);
        check(length <= static_cast<quint64>(bytes.size() - pos - 12), "PNG chunk bounds");
        if (bytes.mid(pos + 4, 4) == "tEXt") {
            auto text = bytes.mid(pos + 8, length);
            auto separator = text.indexOf('\0');
            if (separator >= 0 && text.left(separator) == "chipcae.watermark") {
                check(text.mid(separator + 1) == expected, "watermark UTF-8 equality");
                found = true;
            }
        }
        pos += length + 12;
    }
    check(found, "missing chipcae.watermark tEXt chunk");
}
struct Fixture {
    QTemporaryDir temp;
    QString samples;
    Fixture(QString input) : samples(std::move(input)) {
        check(temp.isValid(), "temporary directory");
    }
    QString root() const { return temp.filePath("runs"); }
    void configure(const QString& fallback = {}, bool fail = false) {
        // Self-hosted solver waits for release; it never acknowledges STOP.
        auto script = temp.filePath("mock-solve");
        auto exe = QCoreApplication::applicationFilePath();
        check(!exe.contains('\''), "fixture executable quoting");
        write(script, ("#!/bin/sh\nexec '" + exe + "' --fixture-solver \"$@\"\n").toUtf8());
        check(QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
              "solver permissions");
        QJsonObject config{{"schema", "chipcae.desktop.config/0.1"},
                           {"run_root", root()},
                           {"entrypoints",
                            QJsonObject{{"import",
                                         QJsonObject{{"source", "real"},
                                                     {"program", "chipcae-import"},
                                                     {"prefix", QJsonArray{}}}},
                                        {"preview",
                                         QJsonObject{{"source", "mock"},
                                                     {"program", PYTHON_EXECUTABLE},
                                                     {"prefix", QJsonArray{PREVIEW_MOCK}}}},
                                        {"solve",
                                         QJsonObject{{"source", "mock"},
                                                     {"program", script},
                                                     {"mpi", "mpirun"},
                                                     {"events_file", "fixture.caelog"}}}}}};
        if (!fallback.isEmpty())
            config["precomputed"] =
                QJsonObject{{"run_dir", fallback}, {"manifest_sha256", QString(64, 'a')}};
        auto path = temp.filePath("config.json");
        write(path, QJsonDocument(config).toJson());
        DesktopConfig::setCurrent(
            DesktopConfig::load({"desktop", "--config", path}, QProcessEnvironment{}));
        qputenv("D14B_FIXTURE_RESULTS", (samples + "/default").toUtf8());
        qputenv("D14B_FIXTURE_GATE", temp.filePath("release").toUtf8());
        qputenv("D14B_FIXTURE_FAIL", fail ? "1" : "0");
    }
    void release() { write(temp.filePath("release"), "go"); }
    QString result(const QString& source) {
        auto dir = temp.filePath("result-" + source);
        copyTree(samples + "/default", dir);
        if (source != "missing")
            write(dir + "/provenance.json",
                  QJsonDocument(QJsonObject{{"schema", "chipcae.provenance/0.1"},
                                            {"source", source},
                                            {"generated_at", "2026-11-17T01:02:03Z"}})
                      .toJson());
        return dir;
    }
    QString previewArguments() const { return temp.filePath("preview-argv.json"); }
    QString previewScript(const QString& gate = {}, bool fail = false) {
        // Adapt the CLI fixture outside the schema-validated document.
        auto previewScript = temp.filePath("mock_window_preview.py");
        auto fixtureStack = temp.filePath("preview-input.json");
        write(fixtureStack,
              QJsonDocument(QJsonObject{{"mock",
                                         QJsonObject{{"fixture", samples + "/legacy.vtkhdf"},
                                                     {"argv", previewArguments()},
                                                     {"mode", fail ? "nonzero" : "success"}}}})
                  .toJson());
        auto encoded = [](const QString& value) {
            auto json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
            return json.mid(1, json.size() - 2);
        };
        QByteArray wait;
        if (!gate.isEmpty())
            wait = "from pathlib import Path\nimport time\nPath(" + encoded(gate + ".ready") +
                   ").write_text('ready')\nwhile not Path(" + encoded(gate) +
                   ").exists():\n    time.sleep(0.01)\n";
        write(previewScript,
              "import sys, runpy\n" + wait + "sys.argv[1] = " + encoded(fixtureStack) +
                  "\nrunpy.run_path(" + encoded(PREVIEW_MOCK) + ", run_name='__main__')\n");
        return previewScript;
    }
    void openCase(MainWindow& w) {
        check(w.openCase(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json"),
              "open case fixture");
    }
};
QString assemblyInput() {
    return QString(CHIPCAE_REPOSITORY) + "/schema/examples/assembly/step_frame_parts.assembly.json";
}
QString assemblyMock() {
    return QString(CHIPCAE_REPOSITORY) + "/desktop/tools/mock_assembly_import.py";
}
void importAssembly(MainWindow& w,
                    const QString& input,
                    bool accepted = true,
                    const QString& script = assemblyMock()) {
    QObject receiver;
    int completions = 0;
    bool replaced = false;
    QObject::connect(
        w.importController(), &ImportController::finished, &receiver, [&](bool changed) {
            ++completions;
            replaced = changed;
        });
    check(w.importAssemblyPath(input, PYTHON_EXECUTABLE, {script}),
          "assembly import must start valid schema input");
    check(waitFor([&] { return completions != 0; }), "assembly emits finished within timeout");
    check(completions == 1 && replaced == accepted && !w.importController()->busy(),
          "assembly completion reports expected replacement and becomes idle");
    check(w.importController()->outcome() ==
              (accepted ? ImportOutcome::Accepted : ImportOutcome::Rejected),
          "assembly has expected Accepted or Rejected outcome");
}
CaseTreeModel* assemblyTree(MainWindow& w) {
    auto* tree = w.findChild<CaseTreeModel*>();
    check(tree != nullptr, "window owns case tree");
    return tree;
}
void checkAssembly(MainWindow& w, const QString& annotation) {
    const auto stack = w.document()->stackJson();
    check(stack.contains("layers") && stack.at("layers").is_array() &&
              stack.at("layers").size() == 1,
          "assembly mock installs exactly one layer");
    auto* editor = w.findChild<StackEditor*>();
    check(editor && editor->model()->rowCount() == 1, "assembly refreshes stack editor row");
    const auto& regions = stack.at("layers")[0].at("regions");
    check(regions.is_array() && regions.size() == 1 &&
              regions[0].at("name").as<std::string>() == "lid" &&
              regions[0].at("body").as<std::string>() == "lid",
          "imported layer contains lid region");
    auto* tree = assemblyTree(w);
    auto indexed = tree->locate("/layers/0/regions/0", "bodies-index");
    check(indexed.isValid() && indexed.parent().isValid(), "lid appears under Bodies index");
    check(indexed.parent().data(CaseTreeModel::BodyAnnotationRole) == annotation,
          "Bodies annotation equals sidecar parts.material_approx summary");
    auto displayed = tree->locate("/layers/0/regions/0", "stack");
    check(displayed.isValid() && displayed.parent().isValid() &&
              displayed.parent().data(CaseTreeModel::BodyAnnotationRole).toString() == QString(""),
          "stack display group has no body annotation");
}
// The fixture adapter emits the frozen dual-file protocol independently of the
// shipped mock's current report format. It still uses that mock's stack generator.
QString assemblyReportAdapter(Fixture& f, const QString& mode = "valid") {
    auto encoded = [](const QString& value) {
        const auto json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
        return json.mid(1, json.size() - 2);
    };
    auto root = QString(CHIPCAE_REPOSITORY) + "/tests/contract/fixtures/import-report-1.0";
    if (!QDir(root).exists())
        root = qEnvironmentVariable("CHIPCAE_IMPORT_REPORT_FIXTURE_DIR");
    check(!root.isEmpty() && QDir(root).exists(),
          "set CHIPCAE_IMPORT_REPORT_FIXTURE_DIR to frozen fixtures");
    const auto frozen = f.temp.filePath("frozen-assembly-report.json");
    if (!QFile::exists(frozen))
        check(QFile::copy(root + "/assembly_parts_synthetic/import_report.json", frozen),
              "copy frozen assembly sidecar");
    const auto script = f.temp.filePath("assembly-report.py");
    write(script,
          "import json, runpy, sys\nfrom pathlib import Path\nmode = " + encoded(mode) +
              "\nfrozen = " + encoded(frozen) + "\nfixture = runpy.run_path(" +
              encoded(assemblyMock()) +
              R"PY()
code = fixture['main']()
if code: sys.exit(code)
a=sys.argv[1:]
path=Path(a[a.index('--report')+1])
summary=json.loads(path.read_text())
summary['schema_version']='import-report/1.0'
summary.pop('parts',None)
sidecar=json.loads(Path(frozen).read_text())
assembly=json.loads(Path(a[a.index('--assembly')+1]).read_text())
sidecar['parts']['material_approx']=[{'id':p['id'],'material_approx':p.get('material_approx') is True,'label':'近似材料' if p.get('material_approx') is True else ''} for p in assembly['parts']]
if mode=='false': sidecar['parts']['material_approx']=[{'id':'lid','material_approx':False}]
if mode=='missing-item': sidecar['parts']['material_approx']=[]
if mode=='duplicate': sidecar['parts']['material_approx']=[{'id':'lid','material_approx':False},{'id':'lid','material_approx':True}]
if mode=='no-parts': sidecar.pop('parts')
if mode=='bad-parts': sidecar['parts']=[]
if mode=='bad-material': sidecar['parts']['material_approx']={}
if mode=='bad-bool': sidecar['parts']['material_approx']=[{'id':'lid','material_approx':'true'}]
# Deliberately misleading legacy summary values must never supply the annotation.
if mode in ('false','missing-item','no-parts','bad-parts','bad-material','bad-bool','duplicate'):
    summary['parts']=[{'id':'lid','material_approx':mode!='duplicate'}]
if mode=='nested-summary':
    summary['nested']={'parts':[{'id':'lid','material_approx':False}]}
    summary['parts']={'lid':False}
if mode.startswith('summary-version-') or mode.startswith('sidecar-version-'):
    target=summary if mode.startswith('summary-') else sidecar
    version=mode.split('-version-',1)[1]
    if version=='missing': target.pop('schema_version')
    elif version=='number': target['schema_version']=1
    else: target['schema_version']=version
sidecar_path=Path(a[a.index('-o')+1]).parent/'import_report.json'
sidecar_path.write_text(json.dumps(sidecar))
path.write_text(json.dumps(summary))
)PY");
    return script;
}
QString importDockText(MainWindow& w) {
    QString result;
    for (auto* dock : w.findChildren<QDockWidget*>())
        if (dock->windowTitle() == "Import log")
            for (auto* text : dock->findChildren<QPlainTextEdit*>())
                result += text->toPlainText();
    return result;
}
QString importDetailsText(MainWindow& w) {
    QString result = importDockText(w);
    for (auto* dialog : w.findChildren<QDialog*>()) {
        for (auto* text : dialog->findChildren<QPlainTextEdit*>())
            result += text->toPlainText();
        for (auto* text : dialog->findChildren<QTextEdit*>())
            result += text->toPlainText();
        for (auto* label : dialog->findChildren<QLabel*>())
            result += label->text();
        for (auto* table : dialog->findChildren<QTableView*>()) {
            if (!table->model())
                continue;
            for (int row = 0; row < table->model()->rowCount(); ++row)
                for (int col = 0; col < table->model()->columnCount(); ++col)
                    result += table->model()->index(row, col).data().toString() + '\n';
        }
    }
    return result;
}
// Use the real controller and subscribe before starting: an idle process alone is not success.
PreviewController* previewController(MainWindow& w) {
    auto controllers = w.findChildren<PreviewController*>();
    check(controllers.size() == 1, "window owns one preview controller");
    return controllers.first();
}
QString successfulPreview(MainWindow& w, Fixture& f, const PreviewOptions& options = {}) {
    auto* controller = previewController(w);
    QObject receiver;
    bool finished = false, success = false;
    QObject::connect(controller, &PreviewController::finished, &receiver, [&](bool ok) {
        finished = true;
        success = ok;
    });
    check(w.previewMesh(PYTHON_EXECUTABLE, {f.previewScript()}, options), "digest preview starts");
    check(waitFor([&] { return finished; }) && success, "digest preview finished(true)");
    check(controller->mesh() != nullptr && controller->digest().has_value(),
          "successful preview has mesh and digest");
    auto hash = QString::fromStdString(controller->digest()->mesh_sha256);
    check(QRegularExpression("^[0-9a-f]{64}$").match(hash).hasMatch(),
          "preview digest is 64 lowercase hexadecimal characters");
    return hash;
}
QString differentHash(QString hash) {
    hash[0] = hash[0] == 'a' ? 'b' : 'a';
    return hash;
}
QString digestResult(Fixture& f, const QString& hash) {
    auto dir = f.result("mock");
    auto path = dir + "/manifest.json";
    auto manifest = QJsonDocument::fromJson(read(path)).object();
    manifest.remove("mesh_sha256");
    auto mesh = manifest["mesh"].toObject();
    if (hash.isNull())
        mesh.remove("mesh_sha256");
    else
        mesh["mesh_sha256"] = hash;
    manifest["mesh"] = mesh;
    write(path, QJsonDocument(manifest).toJson());
    ResultSession independent;
    check(independent.open(path), "copied digest manifest opens independently");
    check(independent.meshDigest()["mesh_sha256"].toString() == hash,
          "effective manifest digest equals nested fixture value");
    return path;
}
void checkComparison(MainWindow& w,
                     const QString& path,
                     const QString& hash,
                     MeshSha256Compare expected) {
    ResultSession independent;
    check(independent.open(path), "comparison oracle opens independently");
    QString detail;
    check(independent.comparePreviewMeshSha256(hash, &detail) == expected,
          "fixture exercises the intended comparator branch");
    check(w.lastMeshDigestCompare() == expected, "window uses ResultSession comparison enum");
    check(w.lastMeshDigestDetail().toUtf8() == detail.toUtf8(),
          "window retains comparator detail byte for byte");
}
struct ResultSnapshot {
    ResultSession* session;
    ResultView* view;
    QWidget* central;
    QString badge, banner, watermark;
    explicit ResultSnapshot(MainWindow& w)
        : session(w.resultSession()), view(w.resultView()), central(w.centralWidget()),
          badge(w.sourceBadgeText()), banner(w.sourceBannerText()),
          watermark(w.provenanceWatermark()) {}
    void preserved(MainWindow& w) const {
        check(w.resultSession() == session && w.resultView() == view &&
                  w.centralWidget() == central,
              "rejected open preserves session, view and central widget");
        check(w.sourceBadgeText() == badge && w.sourceBannerText() == banner &&
                  w.provenanceWatermark() == watermark,
              "rejected open preserves source text");
    }
    void replaced(MainWindow& w) const {
        check(w.resultSession() && w.resultView() && w.resultSession() != session &&
                  w.resultView() != view && w.centralWidget() == w.resultView(),
              "accepted open installs a new session and central result view");
    }
};
QAction* writeAction(MainWindow& w) {
    QAction* found = nullptr;
    for (auto* action : w.findChildren<QAction*>()) {
        if (action->text() == QStringLiteral("写入 case") && action->isVisible()) {
            check(!found, "one visible exact-text write action");
            found = action;
        }
    }
    check(found != nullptr, "visible exact-text 写入 case action exists");
    return found;
}
PreviewOptions specifiedOptions() {
    PreviewOptions options;
    options.nx = 8;
    options.ny = 9;
    options.levels = 3;
    options.maxRatio = 12;
    return options;
}
void checkPreviewDisplay(MainWindow& w) {
    PreviewView reference;
    check(reference.show(*previewController(w)), "reference PreviewView shows current controller");
    auto* view = w.previewView();
    check(view != nullptr, "successful preview must install a central PreviewView");
    check(w.centralWidget() == view, "PreviewView is the current central widget");
    check(view->displayed() != nullptr, "central preview displays mesh data");
    check(view->colorMode() == PreviewColorMode::Layer, "central preview defaults to Layer colors");
    check(!view->summaryText().isEmpty(), "central preview has a mesh summary");
    check(view->summaryText().toUtf8() == reference.summaryText().toUtf8(),
          "central summary matches reference PreviewView byte for byte");
    check(!w.previewDisplayStale(), "successful display resets stale flag");
    check(w.writePreviewToCaseEnabled() && writeAction(w)->isEnabled(),
          "successful display retains enabled write API and action");
}
void checkPreviewArguments(Fixture& f, const PreviewOptions& expected) {
    const auto args = QJsonDocument::fromJson(read(f.previewArguments())).object();
    check(args.contains("nx") && args.contains("ny") && args.contains("levels") &&
              args.contains("max_ratio") && args.contains("surface"),
          "preview CLI records every requested option field");
    if (expected.nx) {
        check(args["nx"].toInt(-1) == *expected.nx && args["ny"].toInt(-1) == *expected.ny,
              "MainWindow forwards requested nx and ny");
    } else {
        check(args["nx"].isNull() && args["ny"].isNull(), "MainWindow preserves absent nx and ny");
    }
    check(args["levels"].toInt(-1) == expected.levels, "MainWindow forwards requested levels");
    // Exact equality is the brief's forwarding contract (10 and 12 are exactly representable).
    check(args["max_ratio"].toDouble(-1) == expected.maxRatio,
          "MainWindow forwards requested max_ratio exactly");
    if (expected.surface.isEmpty())
        check(args["surface"].isNull(), "MainWindow preserves empty surface option");
    else
        check(args["surface"].toString() == expected.surface,
              "MainWindow forwards the complete surface path including spaces");
}
struct PreviewSnapshot {
    QPointer<PreviewView> view;
    QByteArray summary;
    vtkDataSet* displayed;
    explicit PreviewSnapshot(MainWindow& w)
        : view(w.previewView()), summary(view ? view->summaryText().toUtf8() : QByteArray()),
          displayed(view ? view->displayed() : nullptr) {
        check(view && displayed, "establish a displayed preview before preservation check");
    }
    void preserved(MainWindow& w) const {
        check(view && w.previewView() == view && w.centralWidget() == view,
              "pending or unsuccessful preview preserves the last central preview object");
        check(view->summaryText().toUtf8() == summary && view->displayed() == displayed,
              "pending or unsuccessful preview preserves displayed data and summary");
    }
};
void editThickness(MainWindow& w) {
    auto* editor = w.findChild<StackEditor*>();
    check(editor != nullptr, "window owns StackEditor");
    QObject receiver;
    bool invalidated = false;
    QObject::connect(
        editor, &StackEditor::previewInvalidated, &receiver, [&] { invalidated = true; });
    auto* model = editor->model();
    auto index = model->index(0, LayerModel::Thickness);
    check(index.isValid(), "fixture has an editable layer");
    const double thickness = model->data(index, Qt::EditRole).toDouble();
    check(thickness > 0 && model->setData(index, thickness * 1.1, Qt::EditRole),
          "legal layer thickness edit succeeds");
    check(waitFor([&] { return invalidated; }), "layer edit emits previewInvalidated");
}
void checkMeshOptions(const MeshOptions& actual, const MeshOptions& cached) {
    check(actual.nx == cached.nx && actual.ny == cached.ny && actual.levels == cached.levels &&
              actual.cellBudget == cached.cellBudget && actual.maxRatio == cached.maxRatio,
          "write restores all five cached MeshOptions fields exactly");
}
void editMeshOptions(MainWindow& w, const MeshOptions& cached) {
    auto edited = cached;
    edited.nx.reset();
    edited.ny.reset();
    edited.levels = 0;
    edited.cellBudget += 100;
    // The brief requires exact equality; fixture ratios 10 and 12 are exactly representable.
    edited.maxRatio = cached.maxRatio == 12 ? 10 : 12;
    w.document()->setMeshOptions(edited);
}
jobs::Job persistedJob(const QString& root) {
    auto dirs = runDirectories(root);
    check(dirs.size() == 1, "exactly one service job persisted");
    jobs::Job job;
    check(job.ParseFromString(read(dirs.first() + "/job.pb").toStdString()),
          "valid persisted service Job");
    return job;
}
QJsonObject documentMesh(MainWindow& w) {
    return QJsonDocument::fromJson(
               QByteArray::fromStdString(w.document()->toJson()["mesh"].to_string()))
        .object();
}
QJsonObject submittedMesh(const jobs::Job& job) {
    return QJsonDocument::fromJson(
               read(QString::fromStdString(job.result_dir()) + "/inputs/case.json"))
        .object()["mesh"]
        .toObject();
}
struct SubmitMeshState {
    int nx = 0;
    bool locked = false;
    bool named = false;
    bool enabled = true;
    QString tooltip;
};
SubmitMeshState submitMeshState(const SubmitDialog& dialog) {
    SubmitMeshState state;
    state.nx = dialog.meshNx();
    state.locked = dialog.meshNxLocked();
    if (auto* spin = dialog.findChild<QSpinBox*>("meshNx")) {
        state.named = true;
        state.enabled = spin->isEnabled();
        state.tooltip = spin->toolTip();
    }
    return state;
}
SubmitMeshState rejectSubmitMenu(MainWindow& w) {
    QAction* submit = nullptr;
    for (auto* action : w.findChildren<QAction*>())
        if (action->text() == QStringLiteral("Submit")) {
            check(!submit, "one Submit menu action");
            submit = action;
        }
    check(submit != nullptr, "Submit menu action exists");
    SubmitMeshState state;
    bool inspected = false;
    // Inspect during exec(), and reject before making assertions that can throw.
    QTimer::singleShot(0, &w, [&] {
        if (auto* dialog = dynamic_cast<SubmitDialog*>(QApplication::activeModalWidget())) {
            state = submitMeshState(*dialog);
            inspected = true;
            dialog->reject();
        }
    });
    submit->trigger();
    check(inspected, "queued callback inspects the actual modal SubmitDialog");
    return state;
}
void checkSubmitMeshState(const SubmitMeshState& state, bool locked, int nx) {
    check(state.nx == nx, "Submit menu displays the expected document or session nx");
    check(state.locked == locked, "Submit dialog reports expected preview mesh lock");
    check(state.named, "Mesh nx spin has stable object name meshNx");
    check(state.enabled == !locked, "only an unlocked Mesh nx spin is enabled");
    check(state.tooltip == (locked ? QStringLiteral("沿用预览写入 case 的网格参数") : QString()),
          "Mesh nx tooltip reflects preview lock exactly");
}
QPushButton* button(MainWindow& w, const QString& text) {
    for (auto* b : w.findChildren<QPushButton*>())
        if (b->text().compare(text, Qt::CaseInsensitive) == 0)
            return b;
    return nullptr;
}
void checkCanRestart(MainWindow& w, Fixture& f) {
    auto controllers = w.findChildren<PreviewController*>();
    check(controllers.size() == 1, "window owns preview controller");
    bool finished = false, success = false;
    QObject receiver;
    QObject::connect(controllers.first(), &PreviewController::finished, &receiver, [&](bool ok) {
        finished = true;
        success = ok;
    });
    check(w.previewMesh(PYTHON_EXECUTABLE, {f.previewScript()}),
          "terminal job permits another preview");
    check(waitFor([&] { return finished; }) && success && controllers.first()->mesh(),
          "preview after terminal job produces mesh");
    check(w.submitCurrentCase(), "terminal job permits another submit");
    check(runDirectories(f.root()).size() == 2, "second submit creates a new service job");
}
void sourceChecks(MainWindow& w, const QString& source) {
    auto badge = w.sourceBadgeText(), banner = w.sourceBannerText();
    auto watermark = w.provenanceWatermark();
    if (source == "real") {
        check(badge.contains("真实计算"), "real badge");
        check(banner.isEmpty() && watermark.isEmpty(), "pure real has no banner/watermark");
    } else {
        auto label = source == "mock"          ? QString("MOCK")
                     : source == "precomputed" ? QString("预计算")
                                               : QString("来源未知");
        check(badge.contains(label), "non-real source badge");
        check(!banner.isEmpty(), "non-real persistent banner");
        check(watermark == (source == "precomputed" ? "预计算" : "MOCK"), "source watermark");
        check(!(badge + banner + w.monitorStatusText()).contains("真实计算"),
              "non-real must not claim real computation");
    }
    for (auto name : {"warpage_pv", "U_mag_max", "T_max"}) {
        auto original = w.resultView()->summary(name);
        check(!original.isEmpty(), "original summary available");
        auto summary = w.summaryWithSource(name);
        check(summary.contains(original), "source summary preserves ResultView text");
        if (source == "real")
            check(summary == original, "real summary unchanged");
        else if (source == "mock" || source == "precomputed")
            check(summary.endsWith(source == "mock" ? "（MOCK）" : "（预计算）"),
                  "source summary suffix");
    }
}
} // namespace
int main(int argc, char** argv) {
    // A real child process gives the service observable completion/failure without mutation seams.
    if (argc > 1 && QByteArray(argv[1]) == "--fixture-solver") {
        QCoreApplication app(argc, argv);
        auto args = app.arguments();
        auto out = args.value(args.indexOf("--out") + 1);
        QElapsedTimer deadline;
        deadline.start();
        while (!QFile::exists(qEnvironmentVariable("D14B_FIXTURE_GATE")) &&
               deadline.elapsed() < 60000)
            QThread::msleep(10);
        const auto stderrText = qgetenv("D14B_FIXTURE_STDERR");
        if (!stderrText.isEmpty())
            std::cerr << stderrText.constData() << std::flush;
        if (qEnvironmentVariable("D14B_FIXTURE_FAIL") == "1")
            return 9;
        copyTree(qEnvironmentVariable("D14B_FIXTURE_RESULTS"), out);
        // The monitor reads the configured binary log, independently of the mock JSON exit.
        {
            chipcae::io::EventLogWriter writer((out + "/fixture.caelog").toStdString());
            writer.append({1, 0, chipcae::io::KernelHello{}});
            writer.append({2, 0, chipcae::io::KernelExit{0, 0, "end_reached"}});
        }
        write(out + "/mock-events.jsonl",
              "{\"exit\":{\"exit_code\":0,\"reason\":\"end_reached\"}}\n");
        return 0;
    }
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    if (argc != 2)
        return 2;
    int failures = 0;
    auto test = [&](const char* name, const std::function<void()>& run) {
        try {
            run();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    };
    using Choice = MainWindow::MeshDigestDialogChoice;
    test("schema default constructor uses process locator inputs", [&] {
        const auto source = QString(CHIPCAE_REPOSITORY) + "/schema";
        const auto args = QCoreApplication::arguments();
        const auto env = QProcessEnvironment::systemEnvironment();
        const auto executableDir = QCoreApplication::applicationDirPath();
        MainWindow w;
        check(w.schemaDirectory() ==
                  DesktopConfig::locateSchemaDir(args, env, executableDir, source),
              "default window forwards process args, environment, executable and source fallback");
        check(QFileInfo(w.schemaDirectory() + "/case-1.0.schema.json").isFile(),
              "default window schema directory contains marker file");
        if (DesktopConfig::locateSchemaDir(args, env, executableDir, {}).isEmpty())
            check(w.schemaDirectory() == QFileInfo(source).canonicalFilePath(),
                  "default window uses canonical source directory when implicit candidates miss");
    });
    test("schema constructor preserves QWidget parent compatibility", [&] {
        QWidget parent;
        MainWindow w(&parent);
        check(w.parentWidget() == &parent, "existing parent constructor preserves ownership");
    });
    test("schema CLI override selects temporary directory", [&] {
        QTemporaryDir temp;
        const auto directory = schemaFixture(temp, "cli/schema");
        const QStringList args{"app", "--schema-dir", directory};
        const QProcessEnvironment env;
        MainWindow w(args, env);
        checkSchemaHit(w, directory, args, env);
        check(w.schemaDirectory() !=
                  QFileInfo(QString(CHIPCAE_REPOSITORY) + "/schema").canonicalFilePath(),
              "CLI override differs from source schema directory");
    });
    test("schema environment override selects temporary directory", [&] {
        QTemporaryDir temp;
        const auto directory = schemaFixture(temp, "environment/schema");
        const QStringList args{"app"};
        QProcessEnvironment env;
        env.insert("CHIPCAE_SCHEMA_DIR", directory);
        MainWindow w(args, env);
        checkSchemaHit(w, directory, args, env);
    });
    for (const bool validEnvironment : {true, false}) {
        test(validEnvironment ? "schema CLI takes priority over valid environment"
                              : "schema CLI takes priority over invalid environment",
             [&] {
                 QTemporaryDir temp;
                 const auto cli = schemaFixture(temp, "cli/schema");
                 const auto other = schemaFixture(temp, "other/schema");
                 const QStringList args{"app", "--schema-dir", cli};
                 QProcessEnvironment env;
                 env.insert("CHIPCAE_SCHEMA_DIR",
                            validEnvironment ? other : temp.filePath("missing"));
                 MainWindow w(args, env);
                 checkSchemaHit(w, cli, args, env);
             });
    }
    // Isolated layouts catch a missing executableDir argument or a source-only fallback.
    for (const auto& layout :
         {QStringList{
              "macOS Resources", "App.app/Contents/MacOS", "App.app/Contents/Resources/schema"},
          QStringList{"installed prefix", "prefix/bin", "prefix/share/chipcae/schema"},
          QStringList{"adjacent schema", "bin", "bin/schema"}}) {
        test(("schema implicit layout: " + layout[0]).toUtf8().constData(), [&] {
            QTemporaryDir temp;
            const auto directory = schemaFixture(temp, layout[2]);
            const auto executableDir = temp.filePath(layout[1]);
            check(QDir().mkpath(executableDir), "fixture executable directory");
            const QStringList args{"app"};
            const QProcessEnvironment env;
            MainWindow w(args, env, executableDir);
            checkSchemaHit(w, directory, args, env, executableDir);
        });
    }
    test("schema compile time fallback uses supplied directory", [&] {
        QTemporaryDir temp;
        const auto directory = schemaFixture(temp, "fallback/schema");
        const QStringList args{"app"};
        const QProcessEnvironment env;
        MainWindow w(args, env, {}, directory);
        checkSchemaHit(w, directory, args, env, {}, directory);
    });
    test("schema all empty locator inputs fall back to source directory", [&] {
        const QStringList args;
        const QProcessEnvironment env;
        check(DesktopConfig::locateSchemaDir(args, env, {}, {}).isEmpty(),
              "all empty locator inputs return no candidate");
        MainWindow w(args, env);
        const auto source = QString(CHIPCAE_REPOSITORY) + "/schema";
        check(w.schemaDirectory() == source,
              "empty locator result uses source schema concatenation");
        check(QFileInfo(w.schemaDirectory()).canonicalFilePath() ==
                  QFileInfo(source).canonicalFilePath(),
              "source fallback points at source schema directory");
    });
    for (const auto* invalid :
         {"missing argument", "empty argument", "nonexistent", "no marker", "duplicate"}) {
        test((QString("schema rejects CLI override: ") + invalid).toUtf8().constData(), [&] {
            QTemporaryDir temp;
            const auto fallback = schemaFixture(temp, "valid-fallback/schema");
            const auto unmarked = temp.filePath("unmarked");
            check(QDir().mkpath(unmarked), "unmarked fixture directory");
            QStringList args{"app", "--schema-dir"};
            const QString mode = invalid;
            if (mode == "empty argument")
                args << "";
            else if (mode == "nonexistent")
                args << temp.filePath("missing");
            else if (mode == "no marker")
                args << unmarked;
            else if (mode == "duplicate")
                args << fallback << "--schema-dir" << fallback;
            checkSchemaError(args, QProcessEnvironment{}, fallback, "--schema-dir");
        });
    }
    for (const auto* invalid : {"empty", "nonexistent", "no marker"}) {
        test((QString("schema rejects environment override: ") + invalid).toUtf8().constData(),
             [&] {
                 QTemporaryDir temp;
                 const auto fallback = schemaFixture(temp, "valid-fallback/schema");
                 const auto unmarked = temp.filePath("unmarked");
                 check(QDir().mkpath(unmarked), "unmarked fixture directory");
                 const QString mode = invalid;
                 QProcessEnvironment env;
                 env.insert("CHIPCAE_SCHEMA_DIR",
                            mode == "empty"         ? QString()
                            : mode == "nonexistent" ? temp.filePath("missing")
                                                    : unmarked);
                 checkSchemaError({"app"}, env, fallback, "CHIPCAE_SCHEMA_DIR");
             });
    }
    test("schema directory is stable across construction and cached after marker removal", [&] {
        QTemporaryDir temp;
        const auto directory = schemaFixture(temp, "cached/schema");
        const QStringList args{"app", "--schema-dir", directory};
        const QProcessEnvironment env;
        MainWindow first(args, env), second(args, env);
        checkSchemaHit(first, directory, args, env);
        checkSchemaHit(second, directory, args, env);
        const auto cached = first.schemaDirectory();
        check(first.schemaDirectory() == second.schemaDirectory(),
              "same inputs locate same schema");
        check(QFile::remove(directory + "/case-1.0.schema.json"), "remove cached schema marker");
        check(first.schemaDirectory() == cached && second.schemaDirectory() == cached,
              "accessors retain constructed directory without locating again");
    });
#ifdef Q_OS_LINUX
    test("schema lowercase environment key is ignored on Linux", [&] {
        QTemporaryDir temp;
        const auto fallback = schemaFixture(temp, "fallback/schema");
        const auto other = schemaFixture(temp, "other/schema");
        QProcessEnvironment env;
        env.insert("chipcae_schema_dir", other);
        const QStringList args{"app"};
        MainWindow w(args, env, {}, fallback);
        checkSchemaHit(w, fallback, args, env, {}, fallback);
    });
    test("schema marker filename is case sensitive on Linux", [&] {
        QTemporaryDir temp;
        const auto fallback = schemaFixture(temp, "valid-fallback/schema");
        const auto wrongCase = temp.filePath("wrong-case");
        check(QDir().mkpath(wrongCase), "wrong-case fixture directory");
        write(wrongCase + "/Case-1.0.schema.json", "{}");
        checkSchemaError(
            {"app", "--schema-dir", wrongCase}, QProcessEnvironment{}, fallback, "--schema-dir");
    });
#endif
    test("schema selected directory drives case tree form validation and reload", [&] {
        QTemporaryDir temp;
        const auto directory = schemaFixture(temp, "wired/schema", R"({"type":"string"})");
        MainWindow w({"app", "--schema-dir", directory}, QProcessEnvironment{});
        check(w.openCase(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json"),
              "open case for schema wiring");
        auto* tree = w.findChild<CaseTreeView*>();
        auto* form = w.findChild<SchemaForm*>();
        auto* model = w.findChild<CaseTreeModel*>();
        check(tree && form && model, "window owns case tree model, view and schema form");
        // The case has section nodes rather than a single case root; each binds the whole JSON.
        const auto section = model->locate("/loads", "case");
        check(section.isValid(), "case loads node exists");
        tree->setCurrentIndex(section);
        check(form->document() == w.document()->toJson(),
              "case selection binds full case document");
        check(!form->errors().empty(), "temporary string schema rejects object case document");
        write(directory + "/case-1.0.schema.json", "{}");
        tree->cancelEdit();
        check(form->document() == w.document()->toJson(), "cancel reload preserves case document");
        check(form->errors().empty(),
              "cancel reloads updated permissive schema from selected directory");
    });
    test("File menu exposes distinct assembly import", [&] {
        MainWindow w;
        QMenu* file = nullptr;
        for (auto* action : w.menuBar()->actions())
            if (action->text() == "File")
                file = action->menu();
        check(file != nullptr, "File menu exists");
        QAction* assembly = nullptr;
        QAction* ecad = nullptr;
        for (auto* action : file->actions()) {
            if (action->text() == QStringLiteral("Import assembly…"))
                assembly = action;
            if (action->text() == QStringLiteral("Import ECAD…"))
                ecad = action;
        }
        check(assembly && ecad && assembly != ecad, "File has distinct Import assembly… action");
    });
    test("assembly import annotates Bodies and refreshes stack editor", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        importAssembly(w, assemblyInput());
        checkAssembly(w, QString("近似材料"));
    });
    test("assembly reimport clears obsolete approximate material annotation", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        importAssembly(w, assemblyInput());
        checkAssembly(w, QString("近似材料"));
        auto exact = QJsonDocument::fromJson(read(assemblyInput())).object();
        auto parts = exact["parts"].toArray();
        auto lid = parts[0].toObject();
        lid["material_approx"] = false;
        parts[0] = lid;
        exact["parts"] = parts;
        const auto path = f.temp.filePath("exact.assembly.json");
        write(path, QJsonDocument(exact).toJson());
        importAssembly(w, path);
        checkAssembly(w, QString(""));
    });
    test("rejected assembly preserves stack and existing part summary", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        importAssembly(w, assemblyInput());
        checkAssembly(w, QString("近似材料"));
        const auto before = w.document()->stackJson();
        auto duplicate = QJsonDocument::fromJson(read(assemblyInput())).object();
        auto parts = duplicate["parts"].toArray();
        parts.append(parts[0]);
        duplicate["parts"] = parts;
        const auto path = f.temp.filePath("duplicate.assembly.json");
        write(path, QJsonDocument(duplicate).toJson());
        check(isAssemblyPath(path), "duplicate-ID fixture passes assembly schema detection");
        importAssembly(w, path, false);
        check(w.document()->stackJson() == before, "rejected assembly leaves stack unchanged");
        checkAssembly(w, QString("近似材料"));
    });
    for (const auto* mode : {"valid",
                             "false",
                             "missing-item",
                             "duplicate",
                             "nested-summary",
                             "no-parts",
                             "bad-parts",
                             "bad-material",
                             "bad-bool"}) {
        test((QString("assembly annotation reads only sidecar: ") + mode).toUtf8().constData(),
             [&] {
                 Fixture f(argv[1]);
                 f.configure();
                 MainWindow w;
                 f.openCase(w);
                 importAssembly(w, assemblyInput());
                 checkAssembly(w, QString("近似材料"));
                 importAssembly(w, assemblyInput(), true, assemblyReportAdapter(f, mode));
                 const QString m = mode;
                 const bool approx = m == "valid" || m == "duplicate" || m == "nested-summary";
                 checkAssembly(w, approx ? QString("近似材料") : QString{});
                 // Neither an old annotation nor summary decoys may survive a reimport.
                 if (approx) {
                     importAssembly(
                         w, assemblyInput(), true, assemblyReportAdapter(f, "missing-item"));
                     checkAssembly(w, QString{});
                 }
             });
    }
    test("C3 displays split layers rewrite targets and welded interface count", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        importAssembly(w, assemblyInput(), true, assemblyReportAdapter(f));
        const auto text = importDetailsText(w);
        const auto normalized = QString(text).toLower().replace(' ', '_');
        check(normalized.contains("split_layers") || text.contains("拆分"),
              "assembly details identify split layers");
        check(normalized.contains("rewrite_targets") || text.contains("回写") ||
                  text.contains("改写"),
              "assembly details identify rewrite targets");
        check(normalized.contains("welded_interfaces") || text.contains("焊接"),
              "assembly details identify welded interfaces");
        const QRegularExpression weldCount("(?:welded[_ ]interfaces|焊接)[^0-9]{0,32}0",
                                           QRegularExpression::CaseInsensitiveOption);
        check(text.contains("L#0") && text.contains("L#1") && text.contains("region:R#0") &&
                  text.contains("interface:L#1|U") && weldCount.match(text).hasMatch(),
              "assembly details show actual split/rewrite values and labelled zero weld count");
    });
    for (bool summary : {true, false}) {
        for (const auto* version :
             {"missing", "import-report/2.0", "import-report/1.0 ", "number"}) {
            test((QString("P1 import dock ") + (summary ? "summary " : "sidecar ") + version)
                     .toUtf8()
                     .constData(),
                 [&] {
                     Fixture f(argv[1]);
                     f.configure();
                     MainWindow w;
                     f.openCase(w);
                     const auto adapter = assemblyReportAdapter(
                         f,
                         (summary ? QString("summary-version-") : QString("sidecar-version-")) +
                             version);
                     int completions = 0;
                     QObject receiver;
                     QObject::connect(w.importController(),
                                      &ImportController::finished,
                                      &receiver,
                                      [&](bool) { ++completions; });
                     check(w.importAssemblyPath(assemblyInput(), PYTHON_EXECUTABLE, {adapter}),
                           "version import starts");
                     check(waitFor([&] { return completions == 1; }),
                           "version import completes without crash");
                     check(importDockText(w).contains("导入报告版本不受支持"),
                           "P1 unsupported report version reaches import dock");
                     if (summary)
                         check(w.importController()->outcome() == ImportOutcome::Failed,
                               "unsupported summary cannot be Accepted");
                     else {
                         check(w.importController()->outcome() == ImportOutcome::Accepted,
                               "unsupported sidecar preserves matched OK");
                         checkAssembly(w, QString{});
                     }
                 });
        }
    }
    test("assembly to convection to preview to submit to completed results", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        importAssembly(w, assemblyInput());
        checkAssembly(w, QString("近似材料"));
        // Convection is a thermal load; use the same mode switch as the Case menu.
        assemblyTree(w)->setThermalMode(true);
        // Explicit submission fixture: h:2 is a valid input, not the menu default.
        check(!assemblyTree(w)
                   ->addLoad(Json::parse(
                       R"({"type":"convection","target":"face:zmax","h":2,"T_inf":298.15})"))
                   .isEmpty(),
              "add explicit convection submission fixture");
        const auto document = w.document()->toJson();
        check(document.contains("loads") && document.at("loads").is_array(), "case has loads");
        bool convection = false;
        for (const auto& load : document.at("loads").array_range())
            if (load.at("type").as<std::string>() == "convection" &&
                load.at("target").as<std::string>() == "face:zmax")
                convection = true;
        check(convection, "case contains exact convection type and face:zmax target strings");
        auto stack = w.document()->stackJson();
        stack["mock"] = Json::object();
        stack["mock"]["fixture"] = (f.samples + "/legacy.vtkhdf").toStdString();
        w.document()->applyStackJson(stack);
        chipcae::desktop::PreviewOptions options{};
        QObject receiver;
        bool finished = false, success = false;
        QObject::connect(
            previewController(w), &PreviewController::finished, &receiver, [&](bool ok) {
                finished = true;
                success = ok;
            });
        check(w.previewMesh(PYTHON_EXECUTABLE, {PREVIEW_MOCK}, options),
              "imported assembly preview starts");
        check(waitFor([&] { return finished; }) && success, "assembly preview finished(true)");
        check(w.previewView() && w.previewView()->displayed(), "assembly preview displays mesh");
        // The fixture key is only for the preview CLI; finalize validates the stack schema.
        stack.erase("mock");
        w.document()->applyStackJson(stack);
        check(w.writePreviewToCase(), "write assembly preview into case");
        w.setMeshDigestDialogChoice(Choice::Accept);
        check(w.submitCurrentCase(), "assembly case submits");
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED; }),
              "assembly job persists COMPLETED state");
        check(waitFor([&] { return w.resultView() != nullptr; }),
              "assembly completion automatically opens results");
        check(w.centralWidget() == w.resultView() && w.resultView()->error().isEmpty(),
              "assembly workflow ends with central result view without errors");
        w.resultView()->setWarpageScale(10.0);
        check(w.centralWidget() == w.resultView() && w.resultView()->error().isEmpty(),
              "completed assembly results support warpage scaling");
    });
    test("legacy project previews without creating identity", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        const auto legacyCase = f.temp.filePath("legacy.case.json");
        check(w.saveCase(legacyCase), "save independent legacy project bundle");
        const auto identityPath = f.temp.filePath(".chipcae");
        check(!QFileInfo::exists(identityPath), "legacy project has no identity store");
        check(w.openCase(legacyCase), "open legacy project without identity");
        QAction* preview = nullptr;
        for (auto* action : w.menuBar()->actions())
            if (action->menu())
                for (auto* entry : action->menu()->actions())
                    if (entry->text() == "Preview")
                        preview = entry;
        check(preview && preview->isEnabled(), "legacy Preview menu stays enabled");
        auto* controller = previewController(w);
        QObject receiver;
        int completions = 0;
        bool success = false;
        QObject::connect(controller, &PreviewController::finished, &receiver, [&](bool ok) {
            ++completions;
            success = ok;
        });
        const auto script = f.previewScript();
        for (int attempt = 1; attempt <= 2; ++attempt) {
            check(w.previewMesh(PYTHON_EXECUTABLE, {script}), "legacy preview starts");
            check(waitFor([&] { return completions == attempt; }) && success,
                  "legacy preview finishes successfully");
            check(!QFileInfo::exists(identityPath), "legacy preview never initializes identity");
        }
    });
    test("preview options panel belongs to window and has valid defaults", [&] {
        MainWindow w;
        auto* panel = w.previewOptionsPanel();
        check(panel != nullptr, "window must expose a preview options panel");
        check(w.isAncestorOf(panel), "preview options panel is owned by this window");
        const auto options = panel->options();
        check(!options.nx && !options.ny, "panel defaults leave nx and ny automatic");
        check(options.levels == 0, "panel defaults select automatic refinement");
        // The brief requires exact option forwarding; 10 is exactly representable.
        check(options.maxRatio == 10, "panel defaults preserve max_ratio=10 exactly");
        check(options.surface.isEmpty(), "panel defaults leave surface empty");
        check(panel->validationMessage().isEmpty(), "default preview panel is valid");
    });
    for (bool specified : {false, true}) {
        test(specified ? "two-argument preview forwards current nondefault panel options"
                       : "two-argument preview accepts default panel options",
             [&] {
                 Fixture f(argv[1]);
                 MainWindow w;
                 f.openCase(w);
                 auto* panel = w.previewOptionsPanel();
                 check(panel != nullptr, "window must expose a preview options panel");
                 auto options = specified ? specifiedOptions() : PreviewOptions{};
                 if (specified) {
                     options.surface = f.temp.filePath("panel surface mesh with spaces.vtkhdf");
                     panel->setOptions(options);
                 }
                 check(panel->validationMessage().isEmpty(), "preview panel options are valid");
                 auto* controller = previewController(w);
                 QObject receiver;
                 int completions = 0;
                 bool success = false;
                 QObject::connect(
                     controller, &PreviewController::finished, &receiver, [&](bool ok) {
                         ++completions;
                         success = ok;
                     });
                 check(w.previewMesh(PYTHON_EXECUTABLE, {f.previewScript()}),
                       "two-argument preview starts with valid panel options");
                 check(waitFor([&] { return completions != 0; }) && success,
                       "panel preview emits finished(true)");
                 check(completions == 1 && !controller->running(),
                       "panel preview completes once and becomes idle");
                 checkPreviewArguments(f, options);
             });
    }
    test("two-argument preview rereads invalid panel after completed preview", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        auto* panel = w.previewOptionsPanel();
        check(panel != nullptr, "window must expose a preview options panel");
        panel->setOptions(specifiedOptions());
        check(panel->validationMessage().isEmpty(), "first preview has valid panel options");
        auto* controller = previewController(w);
        QObject receiver;
        int completions = 0;
        bool success = false;
        QObject::connect(controller, &PreviewController::finished, &receiver, [&](bool ok) {
            ++completions;
            success = ok;
        });
        const auto script = f.previewScript();
        check(w.previewMesh(PYTHON_EXECUTABLE, {script}), "valid panel preview starts first");
        check(waitFor([&] { return completions != 0; }) && success,
              "valid panel preview emits finished(true) before invalid edit");
        check(completions == 1 && !controller->running(),
              "preview is idle before testing invalid panel rejection");
        PreviewOptions invalid;
        invalid.nx = 8;
        panel->setOptions(invalid);
        check(!panel->validationMessage().isEmpty(), "nx without ny makes panel invalid");
        check(!w.previewMesh(PYTHON_EXECUTABLE, {script}), "invalid panel preview is rejected");
        check(!controller->running(), "invalid panel must not start the preview controller");
        check(w.statusBar()->currentMessage().toUtf8() == panel->validationMessage().toUtf8(),
              "status bar preserves exact panel validation message bytes");
        check(!waitFor([&] { return completions != 1; }, 100) && !controller->running(),
              "invalid panel emits no additional completion and leaves controller idle");
    });
    test("explicit preview options override an invalid panel", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        auto* panel = w.previewOptionsPanel();
        check(panel != nullptr, "window must expose a preview options panel");
        PreviewOptions invalid;
        invalid.nx = 8;
        panel->setOptions(invalid);
        check(!panel->validationMessage().isEmpty(), "panel remains invalid for explicit preview");
        auto options = specifiedOptions();
        options.surface = f.temp.filePath("explicit surface mesh with spaces.vtkhdf");
        auto* controller = previewController(w);
        QObject receiver;
        int completions = 0;
        bool success = false;
        QObject::connect(controller, &PreviewController::finished, &receiver, [&](bool ok) {
            ++completions;
            success = ok;
        });
        check(w.previewMesh(PYTHON_EXECUTABLE, {f.previewScript()}, options),
              "explicit valid options start despite invalid panel");
        check(waitFor([&] { return completions != 0; }) && success,
              "explicit preview with invalid panel emits finished(true)");
        check(completions == 1 && !controller->running(),
              "explicit preview completes once and becomes idle");
        checkPreviewArguments(f, options);
        check(!panel->validationMessage().isEmpty(), "explicit preview leaves panel invalid");
    });
    test("two-argument panel preview rejects a second start while running", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        auto* panel = w.previewOptionsPanel();
        check(panel != nullptr, "window must expose a preview options panel");
        const auto options = specifiedOptions();
        panel->setOptions(options);
        check(panel->validationMessage().isEmpty(), "busy rejection uses valid panel options");
        auto* controller = previewController(w);
        QObject receiver;
        int completions = 0;
        bool success = false;
        QObject::connect(controller, &PreviewController::finished, &receiver, [&](bool ok) {
            ++completions;
            success = ok;
        });
        const auto gate = f.temp.filePath("panel-preview-release");
        const auto script = f.previewScript(gate);
        check(w.previewMesh(PYTHON_EXECUTABLE, {script}), "first panel preview starts");
        check(waitFor([&] { return QFile::exists(gate + ".ready"); }), "preview reaches gate");
        check(controller->running() && completions == 0, "gate holds first panel preview running");
        check(!w.previewMesh(PYTHON_EXECUTABLE, {script}), "second panel preview is rejected");
        check(controller->running() && completions == 0,
              "busy rejection keeps first preview running");
        write(gate, "go");
        check(waitFor([&] { return completions != 0; }) && success,
              "released panel preview emits finished(true)");
        check(completions == 1 && !controller->running(),
              "busy rejection creates no second preview");
        checkPreviewArguments(f, options);
    });
    test("preview display defaults and no case rejection", [&] {
        MainWindow w;
        auto* central = w.centralWidget();
        check(!w.caseIsOpen() && !w.previewMesh(PYTHON_EXECUTABLE, {PREVIEW_MOCK}),
              "preview without an open case is rejected");
        check(!w.previewView() && !w.previewDisplayStale() && w.centralWidget() == central,
              "fresh window keeps placeholder with no preview and no stale display");
    });
    for (bool handwritten : {false, true}) {
        for (bool specified : {false, true}) {
            auto name = QString("preview options reach CLI: %1 %2")
                            .arg(handwritten ? "handwritten stack" : "schema case",
                                 specified ? "specified" : "defaults");
            test(name.toUtf8().constData(), [&] {
                Fixture f(argv[1]);
                MainWindow w;
                if (handwritten) {
                    check(w.loadHandwrittenStack(), "load direct stack preview input");
                    // The direct-stack branch still needs a mesh options object for the
                    // controller's existing effective-options update; keep schema absent.
                    w.document()->applyJson(Json::parse(R"({"mesh":{}})"));
                } else
                    f.openCase(w);
                check(w.document()->toJson().contains("schema") == !handwritten,
                      "fixture selects the intended schema-bundle or direct-stack branch");
                auto options = specified ? specifiedOptions() : PreviewOptions{};
                if (specified)
                    options.surface = f.temp.filePath("surface mesh with spaces.vtkhdf");
                successfulPreview(w, f, options);
                checkPreviewArguments(f, options);
                checkPreviewDisplay(w);
                if (specified)
                    check(w.previewView()->summaryText().section('\n', 0, 0) ==
                              "nx=8 ny=9 levels=3 max_ratio=12",
                          "specified preview summary has the frozen exact first line");
            });
        }
    }
    test("pending first preview keeps placeholder until successful display", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        auto* central = w.centralWidget();
        auto* controller = previewController(w);
        QObject receiver;
        bool finished = false, success = false;
        QObject::connect(controller, &PreviewController::finished, &receiver, [&](bool ok) {
            finished = true;
            success = ok;
        });
        auto gate = f.temp.filePath("preview-release");
        check(w.previewMesh(PYTHON_EXECUTABLE, {f.previewScript(gate)}), "gated preview starts");
        check(waitFor([&] { return QFile::exists(gate + ".ready"); }), "preview reaches gate");
        check(!finished && controller->running(), "gate holds preview before completion");
        check(!w.previewView() && w.centralWidget() == central && !w.previewDisplayStale(),
              "pending first preview leaves placeholder and stale flag unchanged");
        write(gate, "go");
        check(waitFor([&] { return finished; }) && success, "released preview finished(true)");
        checkPreviewDisplay(w);
    });
    test("repeated preview displays the latest mesh summary", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f);
        checkPreviewDisplay(w);
        auto first = w.previewView()->summaryText().toUtf8();
        successfulPreview(w, f, specifiedOptions());
        checkPreviewDisplay(w);
        check(w.previewView()->summaryText().toUtf8() != first,
              "second display replaces the first preview summary");
        check(w.previewView()->summaryText().section('\n', 0, 0) ==
                  "nx=8 ny=9 levels=3 max_ratio=12",
              "second display reflects latest explicit options");
    });
    for (bool priorPreview : {false, true}) {
        for (auto mode : {"failure", "cancel", "start failure"}) {
            auto name = QString("unsuccessful preview preserves display: %1 %2")
                            .arg(priorPreview ? "after success" : "first attempt", mode);
            test(name.toUtf8().constData(), [&] {
                Fixture f(argv[1]);
                MainWindow w;
                f.openCase(w);
                std::optional<PreviewSnapshot> previous;
                if (priorPreview) {
                    successfulPreview(w, f);
                    checkPreviewDisplay(w);
                    previous.emplace(w);
                }
                auto* central = w.centralWidget();
                auto preserved = [&] {
                    if (previous)
                        previous->preserved(w);
                    else
                        check(!w.previewView() && w.centralWidget() == central,
                              "unsuccessful first preview keeps the original central widget");
                };
                auto* controller = previewController(w);
                QObject receiver;
                bool finished = false, success = true;
                QObject::connect(controller, &PreviewController::finished, &receiver, [&](bool ok) {
                    finished = true;
                    success = ok;
                });
                const bool missingProgram = QString(mode) == "start failure";
                auto gate = f.temp.filePath("failed-preview-release");
                auto script = f.previewScript(gate, true);
                bool started = w.previewMesh(missingProgram ? f.temp.filePath("missing-program")
                                                            : QString(PYTHON_EXECUTABLE),
                                             {script});
                check(started || missingProgram, "unsuccessful fixture starts or fails to start");
                preserved();
                if (!missingProgram) {
                    check(waitFor([&] { return QFile::exists(gate + ".ready"); }),
                          "unsuccessful preview reaches gate");
                    check(!finished && controller->running(), "gate holds unsuccessful preview");
                    preserved();
                    if (QString(mode) == "cancel")
                        controller->cancel();
                    else
                        write(gate, "go");
                }
                if (started)
                    check(waitFor([&] { return finished; }) && !success,
                          "unsuccessful preview emits finished(false)");
                check(!controller->running(), "unsuccessful preview is no longer running");
                preserved();
                check(!w.previewDisplayStale(),
                      "failure alone does not invalidate displayed stack");
            });
        }
    }
    test("preview results preview releases replaced views and result controls", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f);
        checkPreviewDisplay(w);
        QPointer<PreviewView> oldPreview = w.previewView();
        w.setMeshDigestDialogChoice(Choice::Accept);
        check(w.openResultsPath(f.result("mock") + "/manifest.json"), "open results after preview");
        check(w.resultView() && w.centralWidget() == w.resultView() && !w.previewView(),
              "results replace central preview and clear preview getter");
        check(waitFor([&] { return oldPreview.isNull(); }), "replaced PreviewView is released");
        QPointer<ResultView> oldResult = w.resultView();
        QPointer<QWidget> controls;
        QPointer<QDockWidget> dock;
        for (auto* widget : w.findChildren<QWidget*>()) {
            if (dynamic_cast<ResultControls*>(widget)) {
                check(!controls, "one result controls widget before replacement");
                controls = widget;
                dock = qobject_cast<QDockWidget*>(widget->parentWidget());
            }
        }
        QPointer<QLabel> watermark;
        for (auto* label : oldResult->findChildren<QLabel*>()) {
            if (label->text() == w.provenanceWatermark())
                watermark = label;
        }
        check(controls && dock && watermark, "result controls dock and watermark are present");
        successfulPreview(w, f, specifiedOptions());
        checkPreviewDisplay(w);
        check(w.resultView() == nullptr, "preview replacement clears resultView getter");
        check(waitFor([&] { return !oldResult && !controls && !dock && !watermark; }),
              "preview replacement releases old result, controls, dock and watermark");
    });
    test("stack invalidation tracks the most recent successful preview display", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        editThickness(w);
        check(!w.previewDisplayStale(), "editing before the first display does not mark it stale");
        successfulPreview(w, f);
        checkPreviewDisplay(w);
        editThickness(w);
        check(waitFor([&] { return w.previewDisplayStale(); }),
              "stack invalidation after a successful display marks the preview stale");
        successfulPreview(w, f);
        checkPreviewDisplay(w);
        check(!w.previewDisplayStale(), "new successful display clears stack staleness");
    });
    test("specified preview to write case preserves effective mesh options", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f, specifiedOptions());
        checkPreviewArguments(f, specifiedOptions());
        checkPreviewDisplay(w);
        const auto effective = previewController(w)->effectiveOptions();
        const auto cellBudget = w.document()->meshOptions().cellBudget;
        check(w.writePreviewToCase(), "displayed preview options write to case and finalize");
        const auto actual = w.document()->meshOptions();
        check(actual.nx == effective.nx && actual.ny == effective.ny &&
                  actual.levels == effective.levels && actual.maxRatio == effective.maxRatio,
              "written nx, ny, levels and maxRatio equal preview effective options exactly");
        check(actual.cellBudget == cellBudget && w.document()->errors().empty(),
              "write retains cellBudget and finalizes without validation errors");
    });
    test("digest defaults and unavailable write leave document unchanged", [&] {
        MainWindow w;
        check(w.meshDigestDialogChoice() == Choice::Unset, "digest hook initially Unset");
        check(w.lastMeshDigestCompare() == MeshSha256Compare::PreviewMissing &&
                  w.lastMeshDigestDetail().isEmpty() && !w.lastOpenCancelledForMeshDigest(),
              "fresh window has no comparison or cancellation");
        auto before = w.document()->toJson();
        check(!w.writePreviewToCaseEnabled() && !w.writePreviewToCase(),
              "write unavailable before a successful preview");
        check(w.document()->toJson() == before, "unavailable write has no document mutation");
        check(!writeAction(w)->isEnabled(), "unavailable write action disabled");
    });
    test("digest mismatch Cancel preserves existing results repeatedly", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        check(w.openResultsPath(f.result("real") + "/manifest.json"), "open original result");
        auto hash = successfulPreview(w, f);
        ResultSnapshot before(w);
        auto other = differentHash(hash);
        auto path = digestResult(f, other);
        auto* stack = w.findChild<StackEditor*>();
        check(stack != nullptr, "existing stack editor before digest cancellation");
        const auto stackBefore = w.document()->stackJson();
        const auto caseBefore = w.document()->toJson();
        const auto rowsBefore = stack->model()->rowCount();
        const auto dirtyBefore = w.document()->isDirty();
        const auto staleBefore = stack->previewStale();
        const auto readOnlyBefore = stack->isReadOnly();
        int invalidated = 0;
        QObject::connect(stack, &StackEditor::previewInvalidated, &w, [&] { ++invalidated; });
        w.setMeshDigestDialogChoice(Choice::Cancel);
        for (int attempt = 0; attempt < 2; ++attempt) {
            check(!w.openResultsPath(path), "mismatched digest Cancel rejects result open");
            before.preserved(w);
            checkComparison(w, path, hash, MeshSha256Compare::Mismatch);
            auto detail = w.lastMeshDigestDetail();
            check(detail.contains(hash) && detail.contains(other),
                  "mismatch detail names both hashes");
            check(w.lastOpenCancelledForMeshDigest(), "digest cancellation is reported");
            check(w.meshDigestDialogChoice() == Choice::Cancel, "Cancel hook persists after use");
            check(w.property("meshDigestWarningText").toString().contains(detail),
                  "hook warning records complete mismatch detail");
            check(stack->model()->rowCount() == rowsBefore &&
                      w.document()->stackJson() == stackBefore &&
                      w.document()->toJson() == caseBefore &&
                      w.document()->isDirty() == dirtyBefore &&
                      stack->previewStale() == staleBefore &&
                      stack->isReadOnly() == readOnlyBefore && invalidated == 0,
                  "digest Cancel preserves stack display document editability and preview");
            check(w.lastOpenResultsStackFillMs() >= 0,
                  "digest Cancel records stack fill decision time");
        }
    });
    test("digest mismatch Accept after Cancel replaces existing results", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        check(w.openResultsPath(f.result("real") + "/manifest.json"), "open original result");
        auto hash = successfulPreview(w, f);
        auto path = digestResult(f, differentHash(hash));
        ResultSnapshot before(w);
        w.setMeshDigestDialogChoice(Choice::Cancel);
        check(!w.openResultsPath(path), "first mismatch is cancelled");
        before.preserved(w);
        w.setMeshDigestDialogChoice(Choice::Accept);
        check(w.openResultsPath(path), "Accept opens the same mismatched manifest");
        before.replaced(w);
        checkComparison(w, path, hash, MeshSha256Compare::Mismatch);
        check(!w.lastOpenCancelledForMeshDigest(), "accepted open clears cancellation");
        check(w.meshDigestDialogChoice() == Choice::Accept, "Accept hook persists after use");
        check(w.property("meshDigestWarningText").toString().contains(w.lastMeshDigestDetail()),
              "accepted hook warning records complete comparator detail");
    });
    test("matching digest opens twice with Cancel hook", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        auto hash = successfulPreview(w, f);
        auto path = digestResult(f, hash);
        w.setMeshDigestDialogChoice(Choice::Cancel);
        // A matching result must never warn, even if the hook would cancel a warning.
        for (int attempt = 0; attempt < 2; ++attempt) {
            ResultSnapshot before(w);
            check(w.openResultsPath(path), "matching digest opens despite Cancel hook");
            before.replaced(w);
            checkComparison(w, path, hash, MeshSha256Compare::Match);
            check(w.lastMeshDigestDetail().isEmpty() && !w.lastOpenCancelledForMeshDigest(),
                  "matching digest has empty detail and no cancellation");
            check(w.meshDigestDialogChoice() == Choice::Cancel, "matching open keeps hook");
            check(w.property("meshDigestWarningText").toString().isEmpty(),
                  "matching digest does not record a warning");
        }
    });
    for (const auto& manifestHash : {QString(), QString("invalid"), QString(64, 'A')}) {
        for (auto choice : {Choice::Accept, Choice::Cancel}) {
            auto name = QString("manifest digest %1 %2")
                            .arg(manifestHash.isNull() ? "missing" : manifestHash,
                                 choice == Choice::Accept ? "Accept" : "Cancel");
            test(name.toUtf8().constData(), [&] {
                Fixture f(argv[1]);
                MainWindow w;
                f.openCase(w);
                check(w.openResultsPath(f.result("real") + "/manifest.json"),
                      "open original result");
                auto hash = successfulPreview(w, f);
                auto path = digestResult(f, manifestHash);
                ResultSnapshot before(w);
                w.setMeshDigestDialogChoice(choice);
                check(w.openResultsPath(path) == (choice == Choice::Accept),
                      "ManifestMissing obeys configured dialog choice");
                if (choice == Choice::Accept)
                    before.replaced(w);
                else
                    before.preserved(w);
                checkComparison(w, path, hash, MeshSha256Compare::ManifestMissing);
                check(w.lastOpenCancelledForMeshDigest() == (choice == Choice::Cancel),
                      "ManifestMissing cancellation follows choice");
                check(w.meshDigestDialogChoice() == choice, "manifest warning keeps hook");
                check(!w.lastMeshDigestDetail().isEmpty() &&
                          w.property("meshDigestWarningText")
                              .toString()
                              .contains(w.lastMeshDigestDetail()),
                      "manifest warning contains full comparator detail");
            });
        }
    }
    for (auto failure : {"missing manifest", "empty steps", "unreadable first step"}) {
        test((QString("failed result open resets digest cancellation: ") + failure)
                 .toUtf8()
                 .constData(),
             [&] {
                 Fixture f(argv[1]);
                 MainWindow w;
                 f.openCase(w);
                 check(w.openResultsPath(f.result("real") + "/manifest.json"),
                       "open original result");
                 auto hash = successfulPreview(w, f);
                 auto path = digestResult(f, differentHash(hash));
                 w.setMeshDigestDialogChoice(Choice::Cancel);
                 check(!w.openResultsPath(path) && w.lastOpenCancelledForMeshDigest(),
                       "establish prior mesh cancellation");
                 ResultSnapshot before(w);
                 auto comparison = w.lastMeshDigestCompare();
                 auto detail = w.lastMeshDigestDetail();
                 auto warning = w.property("meshDigestWarningText");
                 auto bad = f.result("broken") + "/manifest.json";
                 if (QString(failure) == "missing manifest") {
                     check(QFile::remove(bad), "remove copied manifest");
                 } else {
                     auto manifest = QJsonDocument::fromJson(read(bad)).object();
                     if (QString(failure) == "empty steps") {
                         manifest["steps"] = QJsonArray{};
                     } else {
                         auto steps = manifest["steps"].toArray();
                         auto first = steps.first().toObject();
                         first["file"] = "unreadable.vtkhdf";
                         steps[0] = first;
                         manifest["steps"] = steps;
                         write(QFileInfo(bad).dir().filePath("unreadable.vtkhdf"), "not HDF5");
                     }
                     write(bad, QJsonDocument(manifest).toJson());
                 }
                 check(!w.openResultsPath(bad), "broken result open fails before digest warning");
                 before.preserved(w);
                 check(!w.lastOpenCancelledForMeshDigest(), "ordinary failure resets cancellation");
                 check(w.lastMeshDigestCompare() == comparison &&
                           w.lastMeshDigestDetail() == detail,
                       "early failure preserves last completed comparison");
                 check(w.meshDigestDialogChoice() == Choice::Cancel &&
                           w.property("meshDigestWarningText") == warning,
                       "early failure does not consume or replace digest warning");
             });
    }
    test("submit after write-case keeps specified preview mesh", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f, specifiedOptions());
        check(w.writePreviewToCase(), "specified preview writes to case");
        const auto expected = documentMesh(w);
        w.setMeshDigestDialogChoice(Choice::Accept);
        check(w.submitCurrentCase(), "case with written specified preview submits");
        const auto job = persistedJob(f.root());
        const auto submitted = submittedMesh(job);
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED; }),
              "specified preview job completes");
        check(documentMesh(w) == expected, "submit preserves the full written specified mesh");
        check(submitted == documentMesh(w), "submitted mesh equals current document mesh");
        check(submitted["nx"].toInt() == 8 && submitted["ny"].toInt() == 9 &&
                  submitted["levels"].toInt() == 3 && submitted["max_ratio"].toDouble() == 12,
              "submitted specified nx=8 ny=9 levels=3 max_ratio=12 exactly");
        check(submitted["cell_budget"].toInt() == expected["cell_budget"].toInt() &&
                  submitted["cell_budget"] == expected["cell_budget"],
              "submit preserves cell_budget exactly");
    });
    test("submit after write-case keeps automatic preview mesh", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f, PreviewOptions{});
        const auto effective = previewController(w)->effectiveOptions();
        check(effective.nx && effective.ny, "automatic preview provides effective dimensions");
        check(w.writePreviewToCase(), "automatic preview writes to case");
        const auto expected = documentMesh(w);
        w.setMeshDigestDialogChoice(Choice::Accept);
        check(w.submitCurrentCase(), "case with written automatic preview submits");
        const auto submitted = submittedMesh(persistedJob(f.root()));
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED; }),
              "automatic preview job completes");
        check(documentMesh(w) == expected, "submit preserves the full written automatic mesh");
        check(submitted == documentMesh(w), "submitted automatic mesh equals current document");
        check(submitted.contains("nx") && submitted.contains("ny") &&
                  submitted["nx"].toInt() == *effective.nx &&
                  submitted["ny"].toInt() == *effective.ny,
              "automatic preview submission preserves effective nx and ny");
    });
    test("submit twice after write-case keeps mesh", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f, PreviewOptions{});
        const auto effective = previewController(w)->effectiveOptions();
        check(effective.nx && effective.ny, "automatic preview provides effective dimensions");
        check(w.writePreviewToCase(), "automatic preview writes before repeated submit");
        const auto expected = documentMesh(w);
        w.setMeshDigestDialogChoice(Choice::Accept);
        check(w.submitCurrentCase(), "first preview case submit succeeds");
        const auto first = persistedJob(f.root());
        const auto firstDirectories = runDirectories(f.root());
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED; }),
              "first job reaches COMPLETED before another submit");
        // Allow the completion handler to open synthetic results before replacing its monitor.
        check(waitFor([&] { return w.resultView() != nullptr; }), "first results open");
        const auto afterFirst = documentMesh(w);
        check(w.submitCurrentCase(), "second preview case submit succeeds");
        auto newDirectories = runDirectories(f.root());
        check(newDirectories.size() == 2, "two submits persist exactly two run directories");
        for (const auto& dir : firstDirectories)
            newDirectories.removeAll(dir);
        check(newDirectories.size() == 1, "second submit creates one distinct run directory");
        jobs::Job second;
        const auto secondDirectory = newDirectories.first();
        auto readSecond = [&] {
            check(second.ParseFromString(read(secondDirectory + "/job.pb").toStdString()),
                  "second job.pb parses independently of directory iteration order");
            return second.state();
        };
        check(waitFor([&] { return readSecond() == jobs::JOB_STATE_COMPLETED; }),
              "second job completes with the released solver gate");
        check(second.run_id() != first.run_id() && second.result_dir() != first.result_dir(),
              "repeated submissions have distinct run IDs and result directories");
        check(afterFirst == expected && documentMesh(w) == expected,
              "both submits preserve the saved automatic document mesh");
        const auto firstMesh = submittedMesh(first);
        const auto secondMesh = submittedMesh(second);
        check(firstMesh == expected && secondMesh == expected && firstMesh == documentMesh(w) &&
                  secondMesh == documentMesh(w),
              "both submitted meshes equal the saved and current document mesh");
        check(firstMesh.contains("nx") && firstMesh.contains("ny") && secondMesh.contains("nx") &&
                  secondMesh.contains("ny") && firstMesh["nx"].toInt() == *effective.nx &&
                  firstMesh["ny"].toInt() == *effective.ny &&
                  secondMesh["nx"].toInt() == *effective.nx &&
                  secondMesh["ny"].toInt() == *effective.ny,
              "both automatic submissions preserve effective nx and ny");
    });
    test("mesh edit after write-case releases lock", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f, specifiedOptions());
        check(w.writePreviewToCase(), "specified preview writes before mesh edit");
        w.document()->setValue("/mesh/levels", Json(2));
        w.setMeshDigestDialogChoice(Choice::Accept);
        check(w.submitCurrentCase(), "edited preview case submits");
        const auto submitted = submittedMesh(persistedJob(f.root()));
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED; }),
              "edited mesh job completes");
        check(submitted["nx"].toInt() == 4 && submitted["levels"].toInt() == 2,
              "mesh edit releases lock and preserves edited levels while using session nx=4");
    });
    test("reopen case clears preview lock", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f, specifiedOptions());
        check(w.writePreviewToCase(), "specified preview writes before reopen");
        f.openCase(w);
        w.setMeshDigestDialogChoice(Choice::Accept);
        check(w.submitCurrentCase(), "reopened case submits");
        const auto submitted = submittedMesh(persistedJob(f.root()));
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED; }),
              "reopened case job completes");
        check(submitted["nx"].toInt() == 4, "reopening case restores session nx=4 submission");
    });
    test("submit dialog mesh nx lock", [&] {
        SubmitDialog d;
        d.setMeshNx(8);
        d.setMeshNxLocked(true);
        const auto locked = submitMeshState(d);
        auto* meshNx = d.findChild<QSpinBox*>("meshNx");
        for (auto* spin : d.findChildren<QSpinBox*>())
            if (spin != meshNx)
                check(spin->isEnabled(), "locking Mesh nx leaves profile numeric inputs enabled");
        d.setMeshNxLocked(false);
        const auto unlocked = submitMeshState(d);
        check(d.meshNx() == 8 && locked.nx == 8 && unlocked.nx == 8,
              "lock toggles preserve Mesh nx value");
        for (auto* spin : d.findChildren<QSpinBox*>())
            check(spin->isEnabled(), "unlock leaves all numeric inputs enabled");
        checkSubmitMeshState(locked, true, 8);
        checkSubmitMeshState(unlocked, false, 8);

        SubmitDialog large;
        large.setMeshNx(1000001);
        check(large.meshNx() == 1000000, "unlocked Mesh nx retains its existing editable limit");
        large.setMeshNxLocked(true);
        for (const auto nx : {1000001, std::numeric_limits<int>::max()}) {
            large.setMeshNx(nx);
            checkSubmitMeshState(submitMeshState(large), true, nx);
        }
        large.setMeshNxLocked(false);
        checkSubmitMeshState(submitMeshState(large), false, std::numeric_limits<int>::max());

        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        auto options = specifiedOptions();
        options.nx = 1000001;
        successfulPreview(w, f, options);
        check(w.writePreviewToCase(), "preview above editable nx limit writes to case");
        const auto expected = documentMesh(w);
        checkSubmitMeshState(rejectSubmitMenu(w), true, 1000001);
        check(documentMesh(w) == expected && expected["nx"].toInt() == 1000001,
              "displaying large locked nx preserves the written mesh");
        check(runDirectories(f.root()).isEmpty(),
              "large locked nx dialog rejection creates no job");
    });
    test("Submit menu keeps preview lock after cache invalidation", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f, specifiedOptions());
        check(w.writePreviewToCase(), "write specified mesh before inspecting Submit menu");
        const auto expected = documentMesh(w);
        const auto written = rejectSubmitMenu(w);
        check(!w.openCase(f.temp.filePath("missing.json")) &&
                  !w.loadHandwrittenStack(f.temp.filePath("missing-stack.json")),
              "failed replacements are rejected");
        const auto failedReplacement = rejectSubmitMenu(w);
        QObject receiver;
        bool finished = false, success = true;
        QObject::connect(
            previewController(w), &PreviewController::finished, &receiver, [&](bool ok) {
                finished = true;
                success = ok;
            });
        check(w.previewMesh(PYTHON_EXECUTABLE, {f.previewScript({}, true)}, specifiedOptions()),
              "next preview starts and clears the successful preview cache");
        check(waitFor([&] { return finished; }) && !success,
              "failed next preview completes without replacing the mesh");
        check(!w.writePreviewToCaseEnabled(), "failed next preview leaves its write cache empty");
        check(documentMesh(w) == expected, "cache invalidation leaves written mesh unchanged");
        const auto invalidated = rejectSubmitMenu(w);
        check(runDirectories(f.root()).isEmpty(), "rejected Submit dialogs create no jobs");
        checkSubmitMeshState(written, true, 8);
        checkSubmitMeshState(failedReplacement, true, 8);
        checkSubmitMeshState(invalidated, true, 8);
    });
    test("restoring written mesh restores Submit lock", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f, specifiedOptions());
        check(w.writePreviewToCase(), "write specified mesh before restoring an edit");
        const Json expected = w.document()->toJson().at("mesh");
        w.document()->setValue("/mesh/levels", Json(2));
        const auto edited = rejectSubmitMenu(w);
        w.document()->setValue("/mesh", expected);
        const auto restored = rejectSubmitMenu(w);
        check(runDirectories(f.root()).isEmpty(), "restore-lock dialog inspection creates no job");
        checkSubmitMeshState(restored, true, 8);
        checkSubmitMeshState(edited, false, 4);
    });
    for (auto replacement : {"case", "handwritten stack", "ECAD", "assembly"}) {
        test((QString("document replacement clears written preview lock: ") + replacement)
                 .toUtf8()
                 .constData(),
             [&] {
                 Fixture f(argv[1]);
                 f.configure();
                 MainWindow w;
                 f.openCase(w);
                 successfulPreview(w, f, specifiedOptions());
                 check(w.writePreviewToCase(), "write mesh before successful replacement");
                 const Json expected = w.document()->toJson().at("mesh");
                 const auto written = rejectSubmitMenu(w);
                 if (QString(replacement) == "case") {
                     f.openCase(w);
                 } else if (QString(replacement) == "handwritten stack") {
                     check(w.loadHandwrittenStack(), "handwritten replacement succeeds");
                 } else if (QString(replacement) == "assembly") {
                     importAssembly(w, assemblyInput());
                 } else {
                     ImportRequest request;
                     request.input = f.temp.filePath("fixture.xml");
                     request.output = f.temp.filePath("import.stack.json");
                     request.materialMap = f.temp.filePath("material-map.json");
                     request.polyset = f.temp.filePath("import.polyset");
                     request.report = f.temp.filePath("defects.json");
                     request.program = PYTHON_EXECUTABLE;
                     request.prefix = {QString(CHIPCAE_REPOSITORY) +
                                       "/desktop/tools/mock_import.py"};
                     write(request.input, "success");
                     write(request.materialMap, "{}");
                     QObject receiver;
                     bool finished = false, replaced = false;
                     QObject::connect(w.importController(),
                                      &ImportController::finished,
                                      &receiver,
                                      [&](bool ok) {
                                          finished = true;
                                          replaced = ok;
                                      });
                     check(w.importController()->start(request), "ECAD replacement starts");
                     check(waitFor([&] { return finished; }) && replaced,
                           "ECAD successfully replaces the document");
                 }
                 const auto replaced = rejectSubmitMenu(w);
                 // Equal mesh in a new document must not revive the old document's snapshot.
                 w.document()->setValue("/mesh", expected);
                 const auto sameMesh = rejectSubmitMenu(w);
                 check(runDirectories(f.root()).isEmpty(), "replacement dialog creates no job");
                 checkSubmitMeshState(written, true, 8);
                 checkSubmitMeshState(replaced, false, 4);
                 checkSubmitMeshState(sameMesh, false, 4);
             });
    }
    test("write preview restores every field repeatedly and through action", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f);
        auto cached = w.document()->meshOptions();
        check(cached.nx && cached.ny && cached.levels >= 1,
              "preview writes effective mesh options");
        check(w.writePreviewToCaseEnabled(), "successful preview enables cached write");
        auto* action = writeAction(w);
        check(action->isEnabled(), "successful preview enables write action");
        editMeshOptions(w, cached);
        check(w.writePreviewToCase(), "write restores cached options and finalizes");
        checkMeshOptions(w.document()->meshOptions(), cached);
        check(w.document()->meshOptions().levels >= 1 && w.document()->errors().empty(),
              "restored mesh finalizes without document errors");
        check(w.writePreviewToCase(), "cached write is repeatable");
        checkMeshOptions(w.document()->meshOptions(), cached);
        editMeshOptions(w, cached);
        action->trigger();
        checkMeshOptions(w.document()->meshOptions(), cached);
        check(w.document()->errors().empty(), "write action finalizes the restored mesh");
    });
    test("failed finalize retains restored preview options", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f);
        auto cached = w.document()->meshOptions();
        editMeshOptions(w, cached);
        w.document()->setValue("/schema", Json("invalid-case-schema"));
        check(!w.writePreviewToCase(), "unrelated validation failure rejects finalize");
        checkMeshOptions(w.document()->meshOptions(), cached);
        check(!w.document()->errors().empty(), "failed finalize exposes document errors");
        check(w.document()->toJson().at("schema").as<std::string>() == "invalid-case-schema",
              "write does not overwrite unrelated invalid document field");
    });
    for (auto mode : {"failure", "cancel", "start failure"}) {
        test((QString("new preview invalidates cached write: ") + mode).toUtf8().constData(), [&] {
            Fixture f(argv[1]);
            MainWindow w;
            f.openCase(w);
            successfulPreview(w, f);
            check(w.writePreviewToCaseEnabled(), "establish successful preview cache");
            auto* action = writeAction(w);
            check(action->isEnabled(), "establish enabled write action");
            auto* controller = previewController(w);
            QObject receiver;
            bool finished = false, success = true;
            QObject::connect(controller, &PreviewController::finished, &receiver, [&](bool ok) {
                finished = true;
                success = ok;
            });
            auto script = f.temp.filePath("preview-next.py");
            auto ready = f.temp.filePath("preview-ready");
            auto literal = QJsonDocument(QJsonArray{ready}).toJson(QJsonDocument::Compact);
            literal = literal.mid(1, literal.size() - 2);
            write(script,
                  "import pathlib, sys, time\npathlib.Path(" + literal + ").write_text('ready')\n" +
                      (QString(mode) == "cancel" ? "time.sleep(60)\n" : "sys.exit(9)\n"));
            const bool missingProgram = QString(mode) == "start failure";
            bool started = w.previewMesh(missingProgram ? f.temp.filePath("missing-program")
                                                        : QString(PYTHON_EXECUTABLE),
                                         {script});
            check(started || missingProgram, "next preview starts or reports missing executable");
            check(!w.writePreviewToCaseEnabled() && !action->isEnabled(),
                  "new preview disables cached write immediately");
            auto before = w.document()->toJson();
            check(!w.writePreviewToCase() && w.document()->toJson() == before,
                  "pending preview cannot write stale cached options");
            if (QString(mode) == "cancel") {
                check(waitFor([&] { return QFile::exists(ready); }),
                      "cancel fixture process ready");
                controller->cancel();
            }
            if (started)
                check(waitFor([&] { return finished; }) && !success,
                      "failed or cancelled preview emits finished(false)");
            check(!controller->running() && !w.writePreviewToCaseEnabled() && !action->isEnabled(),
                  "unsuccessful preview leaves write disabled");
            before = w.document()->toJson();
            check(!w.writePreviewToCase() && w.document()->toJson() == before,
                  "failed preview cannot restore old options");
        });
    }
    for (auto replacement : {"case", "handwritten stack", "import"}) {
        test(
            (QString("document replacement invalidates preview cache: ") + replacement)
                .toUtf8()
                .constData(),
            [&] {
                Fixture f(argv[1]);
                MainWindow w;
                f.openCase(w);
                auto hash = successfulPreview(w, f);
                auto resultPath = digestResult(f, differentHash(hash));
                w.setMeshDigestDialogChoice(Choice::Cancel);
                auto* action = writeAction(w);
                check(w.writePreviewToCaseEnabled() && action->isEnabled(),
                      "completed preview enables write before replacement");
                check(!w.openCase(f.temp.filePath("missing-case.json")) &&
                          !w.loadHandwrittenStack(f.temp.filePath("missing-stack.json")),
                      "failed document replacements are rejected");
                check(w.writePreviewToCaseEnabled() && action->isEnabled(),
                      "failed replacements preserve completed preview cache");
                check(!w.openResultsPath(resultPath) && w.lastOpenCancelledForMeshDigest(),
                      "failed replacements preserve current document digest warning");
                checkComparison(w, resultPath, hash, MeshSha256Compare::Mismatch);
                if (QString(replacement) == "case") {
                    f.openCase(w);
                } else if (QString(replacement) == "handwritten stack") {
                    check(w.loadHandwrittenStack(), "replace handwritten stack");
                } else {
                    ImportRequest request;
                    request.input = f.temp.filePath("fixture.xml");
                    request.output = f.temp.filePath("import.stack.json");
                    request.materialMap = f.temp.filePath("material-map.json");
                    request.polyset = f.temp.filePath("import.polyset");
                    request.report = f.temp.filePath("defects.json");
                    request.program = PYTHON_EXECUTABLE;
                    request.prefix = {QString(CHIPCAE_REPOSITORY) +
                                      "/desktop/tools/mock_import.py"};
                    write(request.input, "success");
                    write(request.materialMap, "{}");
                    QObject receiver;
                    bool finished = false, replaced = false;
                    QObject::connect(
                        w.importController(), &ImportController::finished, &receiver, [&](bool ok) {
                            finished = true;
                            replaced = ok;
                        });
                    check(w.importController()->start(request), "start replacement import");
                    check(waitFor([&] { return finished; }) && replaced,
                          "import successfully replaces document");
                }
                check(!w.writePreviewToCaseEnabled() && !action->isEnabled(),
                      "successful document replacement disables stale preview write");
                auto before = w.document()->toJson();
                check(!w.writePreviewToCase() && w.document()->toJson() == before,
                      "stale preview options cannot mutate replacement document");
                check(w.openResultsPath(resultPath),
                      "replacement results open despite stale digest and Cancel choice");
                check(w.lastMeshDigestCompare() == MeshSha256Compare::PreviewMissing &&
                          w.lastMeshDigestDetail().isEmpty() && !w.lastOpenCancelledForMeshDigest(),
                      "replacement invalidates preview digest without warning or cancellation");
                hash = successfulPreview(w, f);
                check(!w.openResultsPath(resultPath) && w.lastOpenCancelledForMeshDigest(),
                      "new successful preview restores digest warnings for current document");
                checkComparison(w, resultPath, hash, MeshSha256Compare::Mismatch);
            });
    }
    test("busy rejected preview preserves completed write cache", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        successfulPreview(w, f);
        auto cached = w.document()->meshOptions();
        w.setMeshDigestDialogChoice(Choice::Accept);
        check(w.submitCurrentCase(), "submit establishes busy window after successful preview");
        check(!w.previewMesh(PYTHON_EXECUTABLE, {f.previewScript()}), "busy preview rejected");
        f.release();
        check(w.writePreviewToCaseEnabled() && writeAction(w)->isEnabled(),
              "busy rejection leaves completed preview cache available");
        editMeshOptions(w, cached);
        check(w.writePreviewToCase(), "busy rejection keeps cached write usable");
        checkMeshOptions(w.document()->meshOptions(), cached);
    });
    test("solver fixture self-check", [&] {
        Fixture f(argv[1]);
        f.configure();
        auto config = DesktopConfig::current().launcherConfig();
        config.eventsFile = "fixture.caelog";
        LocalJobService broker(config);
        auto path = f.temp.filePath("fixture-profile.json");
        write(path, QJsonDocument(profile()).toJson());
        jobs::SubmitRequest request;
        request.set_client_request_id(
            QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString());
        auto job = broker.Submit(
            request, QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json", path);
        check(!terminal(job.state()), "fixture service can start solver");
        jobs::JobRef ref;
        ref.set_run_id(job.run_id());
        f.release();
        check(waitFor([&] { return terminal(broker.Get(ref).state()); }), "fixture process exits");
        check(broker.Get(ref).state() == jobs::JOB_STATE_COMPLETED,
              "fixture emits successful KernelExit");
        ResultSession session;
        check(session.open(QString::fromStdString(job.result_dir()) + "/manifest.json"),
              "solver fixture produces readable results");
    });
    test("Preview and Submit actions", [&] {
        MainWindow w;
        QStringList labels;
        for (auto* action : w.findChildren<QAction*>())
            labels << action->text();
        auto text = labels.join('\n');
        check(text.contains("Preview") && text.contains("Submit"),
              "main window exposes Preview and Submit actions");
    });
    test("dialog defaults", [&] {
        SubmitDialog d;
        check(d.profile() == profile(), "default run-profile schema/ranks/cpu/direct fields");
        check(d.meshNx() == 4, "meshNx defaults to four");
        check(!d.profile().contains("np") && !d.profile().contains("nx"), "profile excludes np/nx");
    });
    test("profile persistence and atomic validation", [&] {
        Fixture f(argv[1]);
        SubmitDialog d;
        auto custom = profile();
        custom["threads_per_rank"] = 2;
        d.setProfile(custom);
        d.setMeshNx(8);
        check(d.profile() == custom && d.meshNx() == 8, "profile and mesh setters");
        auto file = f.temp.filePath("profile.json");
        check(d.saveProfile(file), "save valid profile");
        SubmitDialog loaded;
        check(loaded.loadProfile(file) && loaded.profile() == custom, "profile round trip");
        for (auto bytes : {QByteArray("{"),
                           QByteArray("{}"),
                           QByteArray("{\"schema\":\"wrong\",\"ranks\":1}"),
                           QByteArray("{\"schema\":\"chipcae.run_profile/1.0\",\"ranks\":0}")}) {
            write(file, bytes);
            check(!loaded.loadProfile(file) && loaded.profile() == custom,
                  "invalid profile leaves current value unchanged");
        }
    });
    test("missing case and invalid profiles have no submit side effects", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        check(!w.caseIsOpen() && !w.submitCurrentCase(), "missing case rejected");
        check(!QFile::exists(f.root() + "/submit-profile.json") &&
                  runDirectories(f.root()).isEmpty(),
              "no writes or jobs without case");
        f.openCase(w);
        check(w.caseIsOpen(), "opened document is a case");
        for (auto bad : {QJsonObject{},
                         QJsonObject{{"schema", "wrong"}, {"ranks", 1}},
                         QJsonObject{{"schema", "chipcae.run_profile/1.0"}},
                         QJsonObject{{"schema", "chipcae.run_profile/1.0"}, {"ranks", 1.5}}}) {
            w.setSubmitProfile(bad);
            check(!w.submitCurrentCase(), "invalid profile rejected");
            check(!QFile::exists(f.root() + "/submit-profile.json") &&
                      runDirectories(f.root()).isEmpty(),
                  "invalid profile has no side effects");
        }
        check(runDirectories(f.root()).isEmpty(), "service has no persisted jobs");
    });
    test("failed profile persistence prevents submission", [&] {
        Fixture f(argv[1]);
        f.configure();
        check(QDir().mkpath(f.root() + "/submit-profile.json"),
              "block profile file with directory");
        MainWindow w;
        f.openCase(w);
        check(!w.submitCurrentCase(), "profile write failure rejects submission");
        check(runDirectories(f.root()).isEmpty(), "profile write failure creates no service job");
        check(!w.statusBar()->currentMessage().isEmpty(), "profile write failure is reported");
    });
    for (bool preview : {true, false}) {
        test(preview ? "preview recovers from unknown run" : "submit recovers from unknown run",
             [&] {
                 Fixture f(argv[1]);
                 f.configure();
                 MainWindow w;
                 f.openCase(w);
                 check(w.submitCurrentCase(), "create owned job service");
                 f.release();
                 check(waitFor([&] {
                           return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED;
                       }),
                       "initial job completes before replacing reference");
                 w.*member(RunIdMember{}) = QUuid::createUuid().toString(QUuid::WithoutBraces);
                 w.statusBar()->clearMessage();
                 if (preview) {
                     check(w.previewMesh(PYTHON_EXECUTABLE, {f.previewScript()}),
                           "unknown run does not prevent preview");
                     auto controllers = w.findChildren<PreviewController*>();
                     check(controllers.size() == 1, "window owns preview controller");
                     check(waitFor([&] { return !controllers.first()->running(); }),
                           "recovered preview finishes");
                     check(controllers.first()->mesh() != nullptr, "recovered preview has mesh");
                 } else {
                     check(w.submitCurrentCase(), "unknown run does not prevent submission");
                     check(runDirectories(f.root()).size() == 2, "recovered submit creates job");
                 }
                 check(w.statusBar()->currentMessage().contains("Unknown run_id"),
                       "unknown run lookup is reported");
             });
    }
    test("preview finish and busy guards", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        auto previewScript = f.previewScript();
        bool finished = false, success = false;
        // Controllers are QObject children; subscribe before start, including lazily created
        // controllers.
        auto connectController = [&] {
            for (auto* controller : w.findChildren<PreviewController*>())
                QObject::connect(controller, &PreviewController::finished, &w, [&](bool ok) {
                    finished = true;
                    success = ok;
                });
        };
        connectController();
        bool started = w.previewMesh(PYTHON_EXECUTABLE, {previewScript});
        check(started, "previewMesh must start valid fixture");
        connectController();
        check(!w.previewMesh(PYTHON_EXECUTABLE, {previewScript}) && !w.submitCurrentCase(),
              "preview excludes duplicate preview and submit");
        check(waitFor([&] { return finished; }) && success,
              "preview finished(true) within timeout");
        auto controllers = w.findChildren<PreviewController*>();
        check(!controllers.isEmpty() && controllers.first()->mesh() != nullptr,
              "completed preview has mesh");
        checkPreviewDisplay(w);
    });
    test("submit auto monitor and completed results", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        check(w.submitProfile() == profile(), "window default profile");
        check(w.submitCurrentCase(), "valid case submits");
        check(!w.submitCurrentCase() && !w.previewMesh(), "nonterminal job excludes starts");
        auto job = persistedJob(f.root());
        check(!job.run_id().empty() && !terminal(job.state()), "service created nonterminal job");
        auto submitted = QJsonDocument::fromJson(
                             read(QString::fromStdString(job.result_dir()) + "/inputs/case.json"))
                             .object();
        check(submitted["mesh"].toObject()["nx"].toInt() == 4,
              "dialog default meshNx reaches submitted case");
        check(QJsonDocument::fromJson(read(f.root() + "/submit-profile.json")).object() ==
                  profile(),
              "persisted submit profile");
        check(waitFor([&] { return w.monitorStatusText().contains("fixture.caelog"); }),
              "monitor configured event filename");
        check(w.monitorStatusText().contains("CAELOG1") &&
                  !w.monitorStatusText().contains("Legacy CAELOG1"),
              "uppercase monitor format");
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED; }),
              "fixture completed enum");
        check(waitFor([&] { return w.resultView() != nullptr; }),
              "completion automatically opens manifest");
        check(waitFor([&] { return w.monitorStatusText().contains(" | Completed | "); }),
              "completed job monitor refreshed");
        check(!w.monitorStatusText().contains("失败原因"),
              "successful auto-monitor has no failure reason");
        auto* view = w.resultView();
        waitFor([] { return false; }, 600);
        check(w.resultView() == view, "result opened once");
        check(!w.openResultsPath(f.temp.filePath("missing.json")) && w.resultView() == view,
              "failed manifest preserves view");
        checkCanRestart(w, f);
    });
    test("completed job with unopenable manifest shows reason", [&] {
        Fixture f(argv[1]);
        f.configure({}, false);
        const auto emptyStepsDirectory = f.temp.filePath("empty-steps");
        copyTree(f.samples + "/default", emptyStepsDirectory);
        auto manifest =
            QJsonDocument::fromJson(read(emptyStepsDirectory + "/manifest.json")).object();
        manifest["steps"] = QJsonArray{};
        write(emptyStepsDirectory + "/manifest.json", QJsonDocument(manifest).toJson());
        const auto cleanup = qScopeGuard(
            [&] { qputenv("D14B_FIXTURE_RESULTS", (f.samples + "/default").toUtf8()); });
        qputenv("D14B_FIXTURE_RESULTS", emptyStepsDirectory.toUtf8());
        MainWindow w;
        f.openCase(w);
        check(w.submitCurrentCase(), "unopenable manifest fixture submits");
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED; }),
              "unopenable manifest fixture persisted COMPLETED");
        check(waitFor([&] { return w.monitorStatusText().contains(" | Completed | "); }),
              "unopenable manifest job monitor refreshed");
        check(w.monitorStatusText().endsWith(
                  QStringLiteral(" | 无法打开结果：清单中没有任何结果步（steps "
                                 "为空），求解可能未完成或已失败，请查看运行日志")),
              "completed auto-open failure shows exact reason");
        check(w.resultView() == nullptr, "failed auto-open leaves no result view");
    });
    test("failed job with unopenable fallback shows both reasons", [&] {
        const auto cleanup = qScopeGuard([] { qunsetenv("D14B_FIXTURE_STDERR"); });
        qunsetenv("D14B_FIXTURE_STDERR");
        Fixture f(argv[1]);
        const auto emptyStepsDirectory = f.temp.filePath("empty-steps");
        copyTree(f.samples + "/default", emptyStepsDirectory);
        auto manifest =
            QJsonDocument::fromJson(read(emptyStepsDirectory + "/manifest.json")).object();
        manifest["steps"] = QJsonArray{};
        write(emptyStepsDirectory + "/manifest.json", QJsonDocument(manifest).toJson());
        f.configure(emptyStepsDirectory, true);
        MainWindow w;
        f.openCase(w);
        check(w.submitCurrentCase(), "unopenable fallback fixture submits");
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_FAILED; }),
              "unopenable fallback fixture persisted FAILED");
        check(waitFor(
                  [&] {
                      return w.monitorStatusText().endsWith(QStringLiteral(
                          " | 失败原因: Solver/launcher exited abnormally (exit 9) | "
                          "预计算兜底未能打开：无法打开结果：清单中没有任何结果步（steps "
                          "为空），求解可能未完成或已失败，请查看运行日志"));
                  },
                  2000),
              "failed fallback monitor suffix shows exact solver and open-failure reasons");
        check(w.resultView() == nullptr, "failed fallback auto-open leaves no result view");
    });
    test("failed job status shows solver stderr", [&] {
        const auto cleanup = qScopeGuard([] { qunsetenv("D14B_FIXTURE_STDERR"); });
        Fixture f(argv[1]);
        f.configure({}, true);
        qputenv("D14B_FIXTURE_STDERR", "chipcae-solve: fixture stderr line");
        MainWindow w;
        f.openCase(w);
        check(w.submitCurrentCase(), "stderr failure fixture submits");
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_FAILED; }),
              "stderr fixture persisted FAILED");
        check(waitFor([&] {
                  return w.monitorStatusText().endsWith(
                      " | 失败原因: Solver/launcher exited abnormally (exit 9): "
                      "chipcae-solve: fixture stderr line");
              }),
              "failed monitor suffix includes exact failure message, exit code and stderr");
    });
    test("failed job status without stderr", [&] {
        const auto cleanup = qScopeGuard([] { qunsetenv("D14B_FIXTURE_STDERR"); });
        qunsetenv("D14B_FIXTURE_STDERR");
        Fixture f(argv[1]);
        f.configure({}, true);
        MainWindow w;
        f.openCase(w);
        check(w.submitCurrentCase(), "no-stderr failure fixture submits");
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_FAILED; }),
              "no-stderr fixture persisted FAILED");
        check(waitFor([&] {
                  return w.monitorStatusText().endsWith(
                      " | 失败原因: Solver/launcher exited abnormally (exit 9)");
              }),
              "failed monitor suffix without stderr has exact message and exit code");
    });
    test("successful job with stderr has no failure reason", [&] {
        const auto cleanup = qScopeGuard([] { qunsetenv("D14B_FIXTURE_STDERR"); });
        Fixture f(argv[1]);
        f.configure(f.result("precomputed"), false);
        qputenv("D14B_FIXTURE_STDERR", "chipcae-solve: warning on success");
        MainWindow w;
        f.openCase(w);
        check(w.submitCurrentCase(), "successful stderr fixture submits");
        f.release();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_COMPLETED; }),
              "successful stderr fixture persisted COMPLETED");
        check(waitFor([&] { return w.monitorStatusText().contains(" | Completed | "); }),
              "successful stderr job monitor refreshed");
        check(!w.monitorStatusText().contains("失败原因"),
              "successful job with stderr has no failure reason");
        check(!w.monitorStatusText().contains("无法打开结果"),
              "successful auto-open adds no open-failure suffix");
    });
    for (auto source : {"real", "mock", "precomputed", "missing", "REAL"}) {
        test((QString("provenance and screenshot ") + source).toUtf8().constData(), [&] {
            Fixture f(argv[1]);
            MainWindow w;
            auto dir = f.result(source);
            check(w.openResultsPath(dir + "/manifest.json"), "open provenance fixture");
            check(w.lastMeshDigestCompare() == MeshSha256Compare::PreviewMissing &&
                      w.lastMeshDigestDetail().isEmpty() && !w.lastOpenCancelledForMeshDigest(),
                  "result without preview opens with PreviewMissing and no cancellation");
            sourceChecks(w, source);
            auto png = f.temp.filePath("capture.png");
            check(w.captureResults(png), "captureResults wrapper succeeds");
            checkWatermark(png, w.provenanceWatermark().toUtf8());
        });
    }
    for (auto source : {"precomputed",
                        "missing",
                        "missing-time",
                        "invalid-time",
                        "unconfigured",
                        "absent-manifest"}) {
        test((QString("failed job fallback ") + source).toUtf8().constData(), [&] {
            Fixture f(argv[1]);
            QString fallback;
            if (QString(source) != "unconfigured")
                fallback = QString(source) == "absent-manifest" ? f.temp.filePath("absent")
                                                                : f.result(source);
            if (QString(source) == "missing-time" || QString(source) == "invalid-time") {
                QJsonObject provenance{{"schema", "chipcae.provenance/0.1"},
                                       {"source", "precomputed"}};
                if (QString(source) == "invalid-time")
                    provenance["generated_at"] = "invalid timestamp";
                write(fallback + "/provenance.json", QJsonDocument(provenance).toJson());
            }
            f.configure(fallback, true);
            MainWindow w;
            f.openCase(w);
            check(w.submitCurrentCase(), "failure fixture submits");
            check(!persistedJob(f.root()).run_id().empty(), "failure job created");
            f.release();
            check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_FAILED; }),
                  "fixture failed enum");
            if (QString(source) == "unconfigured" || QString(source) == "absent-manifest") {
                waitFor([] { return false; }, 600);
                check(!w.resultView(), "missing fallback never opens results");
            } else {
                check(waitFor([&] { return w.resultView() != nullptr; }),
                      "failed job automatically opens fallback");
                check(w.sourceBannerText().contains("现场求解失败，显示预计算结果"),
                      "failure banner");
                check(!w.sourceBannerText().contains("真实计算"),
                      "fallback never presented as real");
                if (QString(source) == "precomputed") {
                    check(w.provenanceWatermark() == "预计算" &&
                              w.sourceBadgeText().contains("预计算"),
                          "fallback retains provenance");
                    check(w.sourceBannerText().contains("2026-11-17") &&
                              w.sourceBannerText().contains("09:02:03"),
                          "generated_at in Shanghai time");
                } else if (QString(source) == "missing") {
                    check(w.sourceBadgeText().contains("来源未知") &&
                              w.provenanceWatermark() == "MOCK",
                          "missing fallback provenance");
                    check(w.sourceBannerText().contains("生成时间未知"),
                          "missing provenance explicitly reports unknown generation time");
                } else {
                    check(w.provenanceWatermark() == "预计算" &&
                              w.sourceBadgeText().contains("预计算"),
                          "invalid timestamp preserves precomputed source");
                    check(w.sourceBannerText().contains("生成时间未知"),
                          "missing or invalid timestamp is explicit in fallback banner");
                }
            }
            if (QString(source) == "precomputed")
                checkCanRestart(w, f);
        });
    }
    test("monitor broker status failures preserve model log entries and level filtering", [&] {
        MonitorLogFixture f;
        LocalJobService broker(
            LauncherConfig{f.temp.filePath("runs"), "unused-solver", "mpirun", false, true});
        MainWindow w;
        w.monitorRun(
            f.temp.path(), EventFormat::LegacyCaelog1, &broker, "unknown-run", f.eventFile);
        check(waitFor([&] { return w.monitorStatusText().contains(f.eventFile); }),
              "monitor polls before checking log entries during broker failures");
        auto* logs = monitorPanel(w);
        const auto fullText = f.independent.displayedText().toUtf8();
        checkMonitorText(*logs, std::nullopt, fullText);
        waitForMonitorPolls();
        checkMonitorText(*logs, std::nullopt, fullText);

        f.independent.setMinimumLevel(0);
        logs->setMinimumLevel(0);
        const auto filteredText = f.independent.displayedText().toUtf8();
        checkMonitorText(*logs, std::optional<int>{0}, filteredText);
        waitForMonitorPolls();
        checkMonitorText(*logs, std::optional<int>{0}, filteredText);
        logs->clearLevelFilter();
        checkMonitorText(*logs, std::nullopt, fullText);
    });
    test("monitor broker status failures preserve the existing status bar message", [&] {
        MonitorLogFixture f;
        LocalJobService broker(
            LauncherConfig{f.temp.filePath("runs"), "unused-solver", "mpirun", false, true});
        MainWindow w;
        const QString message = "Existing status message";
        w.statusBar()->showMessage(message);
        w.monitorRun(
            f.temp.path(), EventFormat::LegacyCaelog1, &broker, "unknown-run", f.eventFile);
        check(waitFor([&] { return w.monitorStatusText().contains(f.eventFile); }),
              "monitor polls before checking the status bar message");
        check(w.statusBar()->currentMessage() == message,
              "broker lookup failure must preserve the existing status bar message");
        waitForMonitorPolls();
        check(w.statusBar()->currentMessage() == message,
              "repeated broker lookup failures must preserve the existing status bar message");
    });
    test("monitor log panel is absent before monitoring", [&] {
        MainWindow w;
        check(w.monitorLogPanel() == nullptr, "unmonitored window has no monitor log panel");
    });
    test("monitor dock owns a read-only MonitorLogPanel", [&] {
        MonitorLogFixture f;
        MainWindow w;
        f.start(w);
        MonitorLogPanel* installed = nullptr;
        for (QObject* object : w.findChildren<QPlainTextEdit*>())
            if (auto* panel = dynamic_cast<MonitorLogPanel*>(object))
                installed = panel;
        check(installed != nullptr,
              "monitor dock must construct MonitorLogPanel instead of QPlainTextEdit");
        auto* logs = monitorPanel(w);
        check(logs == installed, "getter exposes the monitor dock's installed log panel");
        check(monitorLogDock(w, logs) != nullptr, "log panel belongs to the monitor dock");
        check(logs->isReadOnly(), "window monitor log panel is read-only");
        check(logs->minimumLevel() == std::nullopt, "window monitor starts with all levels");
    });
    test("monitor log entries and direct level filtering survive polling", [&] {
        MonitorLogFixture f;
        MainWindow w;
        f.start(w);
        auto* logs = monitorPanel(w);
        check(waitFor([&] { return !logs->displayedText().isEmpty(); }),
              "monitor polling supplies log entries");
        checkMonitorText(*logs, std::nullopt, f.independent.displayedText().toUtf8());

        f.independent.setMinimumLevel(0);
        check(f.independent.displayedText().toUtf8() == f.filteredText,
              "filtered fixture hides the complete negative line and retains log and diagnostic");
        logs->setMinimumLevel(0);
        checkMonitorText(*logs, std::optional<int>{0}, f.independent.displayedText().toUtf8());
        waitForMonitorPolls();
        checkMonitorText(*logs, std::optional<int>{0}, f.independent.displayedText().toUtf8());

        f.independent.clearLevelFilter();
        logs->clearLevelFilter();
        checkMonitorText(*logs, std::nullopt, f.fullText);
        check(logs->displayedText().toUtf8() == f.independent.displayedText().toUtf8(),
              "clearing the filter restores the independent panel's complete text");
        waitForMonitorPolls();
        checkMonitorText(*logs, std::nullopt, f.fullText);
    });
    test("monitor level control filters the same panel exposed by the getter", [&] {
        MonitorLogFixture f;
        MainWindow w;
        f.start(w);
        auto* logs = monitorPanel(w);
        auto* filter = monitorLevelFilter(monitorLogDock(w, logs));
        check(filter->currentIndex() == 0, "level control defaults to all levels");
        check(waitFor([&] { return !logs->displayedText().isEmpty(); }),
              "monitor polling supplies text before UI filtering");
        checkMonitorText(*logs, std::nullopt, f.fullText);

        filter->setCurrentIndex(1);
        check(w.monitorLogPanel() == logs, "filter control operates on the exposed panel");
        checkMonitorText(*logs, std::optional<int>{0}, f.filteredText);
        waitForMonitorPolls();
        checkMonitorText(*logs, std::optional<int>{0}, f.filteredText);
        filter->setCurrentIndex(0);
        checkMonitorText(*logs, std::nullopt, f.fullText);
    });
    test("repeated monitoring tracks the latest panel and keeps dock controls independent", [&] {
        MonitorLogFixture f;
        MainWindow w;
        f.start(w, "first-monitor");
        QPointer<MonitorLogPanel> first = monitorPanel(w);
        auto* firstDock = monitorLogDock(w, first.data());
        auto* firstFilter = monitorLevelFilter(firstDock);
        w.monitorRun(
            f.temp.path(), EventFormat::LegacyCaelog1, nullptr, "second-monitor", f.eventFile);
        auto* second = monitorPanel(w);
        check(first && second != first.data(), "same directory creates a distinct latest panel");
        auto* secondDock = monitorLogDock(w, second);
        check(secondDock != firstDock, "repeated monitoring creates another dock");
        check(waitFor([&] {
                  return !first->displayedText().isEmpty() && !second->displayedText().isEmpty();
              }),
              "both monitor panels receive log entries");
        checkMonitorText(*first, std::nullopt, f.fullText);
        checkMonitorText(*second, std::nullopt, f.fullText);
        waitForMonitorPolls();
        checkMonitorText(*first, std::nullopt, f.fullText);
        checkMonitorText(*second, std::nullopt, f.fullText);

        firstFilter->setCurrentIndex(1);
        checkMonitorText(*first, std::optional<int>{0}, f.filteredText);
        checkMonitorText(*second, std::nullopt, f.fullText);
        waitForMonitorPolls();
        checkMonitorText(*first, std::optional<int>{0}, f.filteredText);
        checkMonitorText(*second, std::nullopt, f.fullText);
        firstFilter->setCurrentIndex(0);
        auto* secondFilter = monitorLevelFilter(secondDock);
        secondFilter->setCurrentIndex(1);
        checkMonitorText(*first, std::nullopt, f.fullText);
        checkMonitorText(*second, std::optional<int>{0}, f.filteredText);

        const auto docksBefore = w.findChildren<QDockWidget*>().size();
        w.monitorRun(
            f.temp.path(), EventFormat::LegacyCaelog1, nullptr, "first-monitor", f.eventFile);
        check(w.monitorLogPanel() == second && w.findChildren<QDockWidget*>().size() == docksBefore,
              "deduplicated runId preserves the latest panel and does not create another dock");
        delete firstDock;
        check(!first && w.monitorLogPanel() == second,
              "destroying an older dock preserves the latest panel getter");
        delete secondDock;
        check(w.monitorLogPanel() == nullptr,
              "destroying the latest monitor dock clears the panel getter");
    });
    test("empty event file produces an empty monitor log panel after polling", [&] {
        QTemporaryDir temp;
        check(temp.isValid(), "empty monitor temporary directory");
        const QString eventFile = "empty-events.caelog";
        write(temp.filePath(eventFile), {});
        MainWindow w;
        w.monitorRun(temp.path(), EventFormat::LegacyCaelog1, nullptr, {}, eventFile);
        check(waitFor([&] { return w.monitorStatusText().contains(eventFile); }),
              "empty event file is polled before checking its text");
        auto* logs = monitorPanel(w);
        checkMonitorText(*logs, std::nullopt, {});
    });
    test("monitor status format, filename and source", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        auto dir = f.result("mock");
        check(w.openResultsPath(dir + "/manifest.json"), "open monitored result");
        w.monitorRun(dir, EventFormat::LegacyCaelog1, nullptr, {}, "custom-events.caelog");
        check(waitFor([&] { return w.monitorStatusText().contains("custom-events.caelog"); }),
              "status contains configured event filename");
        auto status = w.monitorStatusText();
        check(status.contains("CAELOG1") && !status.contains("Legacy CAELOG1"),
              "monitor format label");
        check(status.contains("MOCK") && !status.contains("真实计算"), "monitor source label");
    });
    test("screenshot wrapper writes provenance text chunk", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        check(w.openResultsPath(f.result("mock") + "/manifest.json"), "open screenshot fixture");
        auto png = f.temp.filePath("mock.png");
        check(w.captureResults(png), "captureResults wrapper succeeds");
        check(w.provenanceWatermark() == "MOCK", "mock screenshot watermark");
        checkWatermark(png, w.provenanceWatermark().toUtf8());
    });
    test("manual stack preserves real source", [&] {
        Fixture f(argv[1]);
        MainWindow w;
        check(w.openResultsPath(f.result("real") + "/manifest.json"), "open real results");
        check(w.loadHandwrittenStack(), "load handwritten template");
        auto text = w.sourceBadgeText() + w.sourceBannerText();
        check(text.contains("叠层为手写模板") || text.contains("manual_stack"),
              "manual stack degradation label");
        check(w.sourceBadgeText().contains("真实计算") && w.provenanceWatermark().isEmpty(),
              "manual stack source remains real");
    });
    test("STOP and Cancel after thirty seconds without ACK", [&] {
        Fixture f(argv[1]);
        f.configure();
        MainWindow w;
        f.openCase(w);
        check(w.submitCurrentCase(), "control fixture submits");
        check(!persistedJob(f.root()).run_id().empty(), "control job created");
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_RUNNING; }),
              "control job running before STOP");
        auto dirs = runDirectories(f.root());
        check(dirs.size() == 1, "one run directory");
        auto* stop = button(w, "STOP");
        check(stop && stop->isEnabled(), "STOP UI available");
        stop->click();
        check(waitFor([&] {
                  auto lines = read(dirs.first() + "/control.jsonl").split('\n');
                  for (const auto& line : lines)
                      if (QJsonDocument::fromJson(line).object()["action"] == "STOP")
                          return true;
                  return false;
              }),
              "STOP reaches Control API file");
        auto* cancel = button(w, "Cancel");
        check(!cancel || !cancel->isEnabled() || cancel->isHidden(),
              "Cancel unavailable before timeout");
        QElapsedTimer elapsed;
        elapsed.start();
        check(waitFor(
                  [&] {
                      cancel = button(w, "Cancel");
                      return cancel && cancel->isEnabled() && !cancel->isHidden();
                  },
                  33000),
              "Cancel exposed after ACK timeout");
        check(elapsed.elapsed() >= 29000, "Cancel waits thirty seconds");
        cancel->click();
        check(waitFor([&] { return persistedJob(f.root()).state() == jobs::JOB_STATE_CANCELLED; }),
              "Cancel API changes job state");
        checkCanRestart(w, f);
    });
    std::cout << "Acceptance failures: " << failures << '\n';
    return failures ? 1 : 0;
}
