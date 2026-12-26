#include "AssemblyImport.hpp"
#include "ImportController.hpp"
#include "ImportSourceDialog.hpp"
#include "MainWindow.hpp"
#include "PreviewController.hpp"
#include "ResultControls.hpp"
#include "ResultView.hpp"
#include "StackEditor.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTimer>
#include <QVTKOpenGLNativeWidget.h>
#include <iostream>
#include <stdexcept>
using namespace chipcae::desktop;
void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
template <class Window>
void wiring(Window& w, const QString& samples) {
    auto filters = ImportSourceDialog::nameFilters().join(' ');
    require(filters.contains("*.tgz") && filters.contains("*.zip") && filters.contains("ODB++") &&
                filters.contains("*.step") && filters.contains("*.stp") &&
                filters.contains("B 档") && filters.contains("disabled"),
            "selector filters");
    QTemporaryDir dir;
    require(dir.isValid(), "temporary directory");
    for (auto suffix : {"xml", "tgz", "zip", "step", "stp", "txt"}) {
        QFile source(dir.filePath(QString("input.") + suffix));
        require(source.open(QIODevice::WriteOnly), "create source fixture");
        source.close();
    }
    for (auto suffix : {"xml", "tgz", "zip"})
        require(ImportSourceDialog::isSupportedImportPath(dir.filePath(QString("input.") + suffix)),
                "supported source");
    require(ImportSourceDialog::isSupportedImportPath(dir.path()), "directory source");
    for (auto suffix : {"step", "stp", "txt"})
        require(
            !ImportSourceDialog::isSupportedImportPath(dir.filePath(QString("input.") + suffix)),
            "unsupported source");
    require(w.loadHandwrittenStack(), "load handwritten template");
    QFile f(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.stack.json");
    require(f.open(QIODevice::ReadOnly), "read template");
    require(w.document()->stackJson() == Json::parse(f.readAll().toStdString()),
            "template content");
    require(w.document()->isDirty(), "template dirty");
    auto* editor = w.template findChild<StackEditor*>();
    require(editor && editor->model()->rowCount() ==
                          static_cast<int>(w.document()->stackJson().at("layers").size()),
            "stack refresh");
    require(editor->model()->flags(editor->model()->index(0, 0)) & Qt::ItemIsEditable,
            "stack editable");
    require(editor->model()->setData(editor->model()->index(0, 0), "edited_substrate"),
            "stack editor accepts edits");
    require(w.document()->stackJson().at("layers")[0].at("name").template as<std::string>() ==
                "edited_substrate",
            "stack edit reaches document");
    QFile materialMap(dir.filePath("material map.json"));
    require(materialMap.open(QIODevice::WriteOnly), "create material map fixture");
    require(materialMap.write("{}") == 2, "write material map fixture");
    materialMap.close();
    auto run = [&](const QByteArray& mode, bool cancel) {
        QFile input(dir.filePath("fixture.xml"));
        require(input.open(QIODevice::WriteOnly | QIODevice::Truncate), "write input");
        input.write(mode);
        input.close();
        auto before = w.document()->stackJson();
        QEventLoop loop;
        bool finished = false, replaced = false;
        auto connection = QObject::connect(
            w.importController(), &ImportController::finished, &loop, [&](bool changed) {
                finished = true;
                replaced = changed;
                loop.quit();
            });
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        ImportRequest request;
        request.input = input.fileName();
        request.output = dir.filePath("import.stack.json");
        request.materialMap = materialMap.fileName();
        request.polyset = dir.filePath("import.polyset");
        request.report = dir.filePath("defects.json");
        request.kind = ImportKind::Ecad;
        request.program = PYTHON_EXECUTABLE;
        request.prefix = {MOCK_SCRIPT};
        require(w.importController()->start(request), "start ImportRequest");
        require(w.importController()->busy(), "controller running");
        if (cancel) {
            require(!w.loadHandwrittenStack() && w.document()->stackJson() == before,
                    "handwritten template blocked during import");
            require(
                !w.openCase(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json"),
                "open case blocked during import");
            QTimer::singleShot(100, &loop, [&] { w.cancelImport(); });
        }
        loop.exec();
        QObject::disconnect(connection);
        require(finished, "import finished");
        if (cancel)
            require(!replaced && w.document()->stackJson() == before, "cancel preserves stack");
        else
            require(replaced && w.document()->stackJson() != before &&
                        editor->model()->rowCount() ==
                            static_cast<int>(w.document()->stackJson().at("layers").size()),
                    "A import refresh");
    };
    require(w.openCase(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json"),
            "load case and materials for validated import");
    const auto beforeLegacy = w.document()->stackJson();
    require(!w.importEcadPath(dir.filePath("input.xml"), PYTHON_EXECUTABLE, {MOCK_SCRIPT}),
            "legacy import rejects missing material map");
    require(w.importController()->error() == "material map required" &&
                w.importController()->outcome() == ImportOutcome::Failed &&
                !w.importController()->busy() &&
                !w.importController()->needsMaterialMapReselect() &&
                w.document()->stackJson() == beforeLegacy,
            "legacy rejection preserves document without starting import");
    run("hang", true);
    run("success", false);
    require(w.openResultsPath(samples + "/default/manifest.json"), "open results");
    require(w.centralWidget() == w.resultView() && w.resultView()->error().isEmpty(),
            "central result view");
    require(w.resultView()->loadStep(*w.resultSession(), 1), "load next step");
    require(!w.resultSession()->summary().isEmpty(), "summary available");
    auto summary = w.resultSession()->summary().first().toObject();
    require(!w.resultView()->summary(summary["name"].toString()).contains("unavailable"),
            "summary readable");
    require(w.openResultsPath(samples + "/hex_only/manifest.json"), "open uncut results again");
    require(w.resultView()->error().isEmpty(), "uncut result view");
    auto* previousView = w.resultView();
    require(!w.openResultsPath(samples + "/missing/manifest.json"), "invalid results rejected");
    require(w.resultView() == previousView, "failed open keeps the previous result view");
    require(w.property("openResultsErrorText").toString() ==
                QStringLiteral("无法打开结果：结果目录不存在"),
            "missing directory has exact Chinese openResultsErrorText");
    require(w.centralWidget() == w.resultView(), "preserve results on failure");
}
void selectableEcadFilters(MainWindow& w) {
    bool inspected = false, excludesStep = false, existingFile = false;
    QTimer::singleShot(0, &w, [&] {
        auto* dialog = w.findChild<QFileDialog*>();
        if (!dialog)
            return;
        inspected = true;
        const auto filters = dialog->nameFilters().join(' ');
        excludesStep = !filters.contains("step", Qt::CaseInsensitive) &&
                       !filters.contains("stp", Qt::CaseInsensitive);
        existingFile = dialog->fileMode() == QFileDialog::ExistingFile &&
                       dialog->testOption(QFileDialog::DontUseNativeDialog);
        dialog->reject();
    });
    require(ImportSourceDialog::getImportPath(&w).isEmpty(), "cancel ECAD selector");
    require(inspected && existingFile && excludesStep,
            "selectable ECAD filters exclude STEP/STP and retain non-native ExistingFile mode");
}
void assemblyWiring(MainWindow& w) {
    const auto input =
        QString(CHIPCAE_REPOSITORY) + "/schema/examples/assembly/step_frame_parts.assembly.json";
    const auto mock = QString(CHIPCAE_REPOSITORY) + "/desktop/tools/mock_assembly_import.py";
    require(isAssemblyPath(input), "I2 is an assembly path");
    QTemporaryDir temp;
    require(temp.isValid(), "assembly temporary directory");
    QFile ordinary(temp.filePath("ordinary.json"));
    require(ordinary.open(QIODevice::WriteOnly) && ordinary.write("{}") == 2,
            "write ordinary JSON");
    ordinary.close();
    const auto before = w.document()->stackJson();
    QObject receiver;
    int completions = 0;
    bool replaced = false;
    QObject::connect(
        w.importController(), &ImportController::finished, &receiver, [&](bool changed) {
            ++completions;
            replaced = changed;
        });
    require(!w.importEcadPath(input, PYTHON_EXECUTABLE, {mock}),
            "ECAD hook rejects assembly input");
    require(!w.importEcadPath(ordinary.fileName(), PYTHON_EXECUTABLE, {mock}) &&
                !w.importAssemblyPath(ordinary.fileName(), PYTHON_EXECUTABLE, {mock}),
            "both hooks reject ordinary JSON");
    require(!w.importAssemblyPath({}, PYTHON_EXECUTABLE, {mock}) &&
                !w.importAssemblyPath(temp.filePath("missing.json"), PYTHON_EXECUTABLE, {mock}),
            "assembly hook rejects empty and missing paths");
    QCoreApplication::processEvents();
    require(completions == 0 && !w.importController()->busy() &&
                w.document()->stackJson() == before,
            "invalid import paths emit no completion and preserve idle document");
    auto import = [&](const QString& path) {
        const int previous = completions;
        QEventLoop loop;
        auto connection = QObject::connect(
            w.importController(), &ImportController::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        require(w.importAssemblyPath(path, PYTHON_EXECUTABLE, {mock}),
                "assembly hook starts valid I2 input");
        require(!w.importAssemblyPath(path, PYTHON_EXECUTABLE, {mock}),
                "busy assembly hook rejects duplicate start");
        if (completions == previous)
            loop.exec();
        QObject::disconnect(connection);
        require(completions == previous + 1 && replaced && !w.importController()->busy() &&
                    w.importController()->outcome() == ImportOutcome::Accepted,
                "assembly completes once with replacement and Accepted outcome");
    };
    import(input);
    const auto upper = temp.filePath("assembly.JSON");
    require(QFile::copy(input, upper) && isAssemblyPath(upper), "uppercase assembly fixture");
    import(upper);
}
namespace {
int convectionDefaultAcceptance() {
    int failures = 0;
    const auto run = [&](const char* name, auto test) {
        try {
            test();
            std::cout << "PASS convection default: " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL convection default: " << name << ": " << e.what() << '\n';
        }
    };
    const auto action = [](MainWindow& window, const QString& text) {
        for (auto* candidate : window.findChildren<QAction*>())
            if (candidate->text() == text)
                return candidate;
        require(false, qPrintable(QString("missing exact menu action: ") + text));
        return static_cast<QAction*>(nullptr);
    };
    const auto countLoads = [](const Json& document, const char* type) {
        std::size_t count = 0;
        if (document.contains("loads"))
            for (const auto& load : document.at("loads").array_range())
                if (load.at("type") == type)
                    ++count;
        return count;
    };
    run("empty window", [&] {
        MainWindow window;
        auto* convection = action(window, QString("Add convection load (zmax)"));
        const auto before = window.document()->toJson();
        convection->trigger();
        const auto after = window.document()->toJson();
        require(after == before, "convection action preserves empty document");
        require(countLoads(after, "convection") == 0, "empty window has no convection load");
    });
    run("nonthermal rejection and thermal insertions", [&] {
        MainWindow window;
        require(
            window.openCase(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json"),
            "open convection acceptance case");
        auto* thermal = action(window, QString("Thermal"));
        auto* convection = action(window, QString("Add convection load (zmax)"));
        const auto nonthermal = window.document()->toJson();
        convection->trigger();
        const auto rejected = window.document()->toJson();
        require(rejected == nonthermal, "convection action preserves nonthermal document");
        require(countLoads(rejected, "convection") == 0, "nonthermal case has no convection load");

        thermal->trigger();
        const auto thermalDocument = window.document()->toJson();
        bool hasThermal = false;
        for (const auto& physics : thermalDocument.at("physics").array_range())
            hasThermal |= physics.at("id") == "thermal";
        require(hasThermal, "Thermal action enables thermal physics");
        require(countLoads(thermalDocument, "uniform_temperature") == 0,
                "Thermal action removes uniform temperature");
        require(countLoads(thermalDocument, "fixed_temperature") > 0,
                "Thermal action supplies a fixed-temperature boundary");
        require(countLoads(thermalDocument, "convection") == 0,
                "Thermal action does not create convection before the menu trigger");
        const auto beforeLoads = thermalDocument.at("loads");
        const auto count = beforeLoads.size();
        convection->trigger();
        const auto firstLoads = window.document()->toJson().at("loads");
        require(firstLoads.size() == count + 1, "first convection action appends exactly one load");
        require(countLoads(window.document()->toJson(), "convection") == 1,
                "first convection action creates exactly one convection load");
        for (std::size_t i = 0; i < count; ++i)
            require(firstLoads.at(i) == beforeLoads.at(i), "first insertion preserves prior loads");
        const auto first = firstLoads.at(count);
        require(first.at("type") == "convection", "first appended load has exact convection type");
        require(first.contains("id") && first.at("id").is_string() && !first.at("id").empty(),
                "first appended convection has a generated nonempty ID");
        require(window.document()->validate().empty(), "first convection insertion validates");

        convection->trigger();
        const auto secondLoads = window.document()->toJson().at("loads");
        require(secondLoads.size() == count + 2,
                "repeated convection action appends exactly one more load");
        require(countLoads(window.document()->toJson(), "convection") == 2,
                "repeated convection action leaves exactly two convection loads");
        for (std::size_t i = 0; i < firstLoads.size(); ++i)
            require(secondLoads.at(i) == firstLoads.at(i),
                    "repeated insertion preserves all previous loads");
        const auto second = secondLoads.at(count + 1);
        require(second.at("type") == "convection",
                "second appended load has exact convection type");
        require(second.contains("id") && second.at("id").is_string() && !second.at("id").empty(),
                "second appended convection has a generated nonempty ID");
        require(second.at("id") != first.at("id"), "repeated insertions generate distinct IDs");
        require(window.document()->validate().empty(), "repeated convection insertion validates");

        // Specification literal from the brief and demo_gate, independent of the menu callback.
        const auto expected =
            Json::parse(R"({"type":"convection","target":"face:zmax","h":10,"T_inf":298.15})");
        for (const auto& loads : {firstLoads, secondLoads})
            for (std::size_t i = count; i < loads.size(); ++i) {
                auto appended = loads.at(i);
                appended.erase("id");
                run("appended default object", [&] {
                    if (appended != expected)
                        std::cerr << "expected " << expected << ", got " << appended << '\n';
                    require(appended == expected, "appended convection must match specification");
                });
                run("numeric h is exactly 10", [&] {
                    require(appended.at("h").is_number(), "convection h must be a JSON number");
                    require(appended.at("h") == Json(10), "convection h must equal JSON number 10");
                });
            }
    });
    return failures;
}
void writeBytes(const QString& path, const QByteArray& bytes) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "create fixture parent");
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "open fixture output");
    require(file.write(bytes) == bytes.size(), "write complete fixture");
}
void copyResults(const QString& source, const QString& target) {
    require(QDir().mkpath(target), "create result copy directory");
    QDirIterator it(source, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto path = it.next();
        const auto destination = QDir(target).filePath(QDir(source).relativeFilePath(path));
        require(QDir().mkpath(QFileInfo(destination).absolutePath()), "create result subdirectory");
        require(QFile::copy(path, destination), "copy synthetic result fixture");
    }
}
int resultsErrorAcceptance(const QString& samples) {
    int failures = 0;
    const auto run = [&](const QString& name, auto test) {
        const int before = failures;
        try {
            test();
            if (failures == before)
                std::cout << "PASS results error: " << name.toStdString() << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL results error: " << name.toStdString() << ": " << e.what() << '\n';
        }
    };
    const auto expectText = [&](MainWindow& window, const QString& expected) {
        const auto actual = window.property("openResultsErrorText");
        require(actual.metaType().id() == QMetaType::QString && actual.toString() == expected,
                qPrintable(QString("openResultsErrorText: valid=%1, expected=[%2], actual=[%3]")
                               .arg(actual.isValid())
                               .arg(expected, actual.toString())));
    };
    QTemporaryDir temp;
    require(temp.isValid(), "results error temporary directory");
    const auto defaultManifest = samples + "/default/manifest.json";
    const auto readManifest = [&](const QString& path) {
        QFile file(path);
        require(file.open(QIODevice::ReadOnly), "read error fixture manifest");
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(file.readAll(), &error);
        require(error.error == QJsonParseError::NoError && document.isObject(),
                "error fixture manifest parses as JSON object");
        return document.object();
    };
    run("failure reasons, repeated failure and successful recovery", [&] {
        MainWindow window;
        require(window.openResultsPath(defaultManifest), "open results before error cases");
        const auto checkFailure =
            [&](const QString& name, const QString& path, const QString& expected) {
                for (int attempt = 1; attempt <= 2; ++attempt) {
                    auto* previousView = window.resultView();
                    require(previousView != nullptr, "error case starts with an existing view");
                    require(!window.openResultsPath(path), "invalid results return false");
                    require(window.resultView() == previousView &&
                                window.centralWidget() == previousView,
                            "failed replacement preserves old result view and central widget");
                    run(QString("%1 attempt %2").arg(name).arg(attempt),
                        [&] { expectText(window, expected); });
                }
                run(name + " recovery", [&] {
                    require(window.openResultsPath(defaultManifest),
                            "valid results recover after error");
                    expectText(window, QStringLiteral(""));
                });
            };
        checkFailure("missing directory",
                     temp.filePath("absent/manifest.json"),
                     QStringLiteral("无法打开结果：结果目录不存在"));
        const auto noManifest = temp.filePath("no-manifest");
        require(QDir().mkpath(noManifest), "create directory without manifest");
        checkFailure("missing manifest",
                     noManifest + "/manifest.json",
                     QStringLiteral("无法打开结果：目录中没有 manifest.json"));
        const auto emptyManifest = temp.filePath("empty-manifest/manifest.json");
        writeBytes(emptyManifest, {});
        checkFailure("zero-byte manifest",
                     emptyManifest,
                     QStringLiteral("无法打开结果：manifest.json 不是合法 JSON"));
        for (const auto& name : {"empty-steps", "missing-step", "incomplete-step"}) {
            const auto pack = temp.filePath(name);
            copyResults(samples + "/default", pack);
            const auto path = pack + "/manifest.json";
            auto manifest = readManifest(path);
            auto steps = manifest["steps"].toArray();
            require(!steps.isEmpty() && steps.first().isObject(), "default has a first step");
            QString expected;
            if (QString(name) == "empty-steps") {
                steps = QJsonArray{};
                expected = QStringLiteral("无法打开结果：清单中没有任何结果步（steps 为空），"
                                          "求解可能未完成或已失败，请查看运行日志");
            } else {
                auto step = steps.first().toObject();
                // Nonzero, wider-than-int n catches array-index and narrowing mistakes.
                step["n"] = qint64{4294967313};
                const auto n = step["n"].toInteger();
                if (QString(name) == "missing-step") {
                    step["file"] = "absent.vtkhdf";
                    step.remove("checksum");
                    expected = QStringLiteral("无法载入第 %1 步结果：该步的 VTKHDF 文件不存在，"
                                              "求解可能未完成或已失败")
                                   .arg(n);
                } else {
                    step["complete"] = false;
                    expected =
                        QStringLiteral("无法载入第 %1 步结果：该步尚未写完（complete=false），"
                                       "请等求解结束后再打开")
                            .arg(n);
                }
                steps[0] = step;
            }
            manifest["steps"] = steps;
            writeBytes(path, QJsonDocument(manifest).toJson());
            checkFailure(name, path, expected);
        }
        checkFailure(
            "unmapped session error",
            samples + "/unsupported/manifest.json",
            QStringLiteral("无法打开结果：unsupported event_log_format (only 1 supported)"));
        const auto badChecksum = samples + "/bad_checksum/manifest.json";
        const auto n =
            readManifest(badChecksum)["steps"].toArray().first().toObject()["n"].toInteger();
        checkFailure("view error takes precedence over warnings",
                     badChecksum,
                     QStringLiteral("无法载入第 %1 步结果：step checksum mismatch").arg(n));
    });
    run("mesh digest Cancel clears a previous error and preserves results", [&] {
        MainWindow window;
        require(
            window.openCase(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json"),
            "open case for digest cancellation");
        const auto controllers = window.findChildren<PreviewController*>();
        require(controllers.size() == 1, "window owns a preview controller");
        auto* controller = controllers.first();
        const auto input = temp.filePath("preview-input.json");
        writeBytes(input,
                   QJsonDocument(
                       QJsonObject{{"mock", QJsonObject{{"fixture", samples + "/legacy.vtkhdf"}}}})
                       .toJson());
        QEventLoop loop;
        bool finished = false, success = false;
        QObject::connect(controller, &PreviewController::finished, &loop, [&](bool ok) {
            finished = true;
            success = ok;
            loop.quit();
        });
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        // Exercise the window's real preview completion handler with the existing CLI mock.
        require(controller->start(window.document(),
                                  input,
                                  temp.filePath("preview.vtkhdf"),
                                  {},
                                  PYTHON_EXECUTABLE,
                                  {QString(CHIPCAE_REPOSITORY) + "/desktop/tools/mock_preview.py"}),
                "start digest preview");
        if (!finished)
            loop.exec();
        require(finished && success && controller->digest().has_value() && window.previewView(),
                "real preview finishes successfully with mesh digest and displayed view");
        window.setMeshDigestDialogChoice(MainWindow::MeshDigestDialogChoice::Accept);
        require(window.openResultsPath(defaultManifest), "open old result after preview");
        const auto pack = temp.filePath("digest-mismatch");
        copyResults(samples + "/default", pack);
        const auto path = pack + "/manifest.json";
        auto manifest = readManifest(path);
        auto hash = QString::fromStdString(controller->digest()->mesh_sha256);
        require(!hash.isEmpty(), "preview digest is nonempty");
        hash[0] = hash[0] == 'a' ? 'b' : 'a';
        manifest.remove("mesh_sha256");
        auto mesh = manifest["mesh"].toObject();
        mesh["mesh_sha256"] = hash;
        manifest["mesh"] = mesh;
        writeBytes(path, QJsonDocument(manifest).toJson());
        auto* previousView = window.resultView();
        require(!window.openResultsPath(temp.filePath("before-cancel/manifest.json")),
                "produce an ordinary error before digest cancellation");
        require(window.resultView() == previousView && window.centralWidget() == previousView,
                "ordinary failure before Cancel preserves old result view");
        run("error before Cancel",
            [&] { expectText(window, QStringLiteral("无法打开结果：结果目录不存在")); });
        window.setMeshDigestDialogChoice(MainWindow::MeshDigestDialogChoice::Cancel);
        require(!window.openResultsPath(path), "digest Cancel returns false");
        require(window.lastMeshDigestCompare() == MeshSha256Compare::Mismatch &&
                    window.lastOpenCancelledForMeshDigest(),
                "Cancel is due to a real digest mismatch");
        require(window.resultView() == previousView && window.centralWidget() == previousView,
                "digest Cancel preserves old result view and central widget");
        expectText(window, QStringLiteral(""));
    });
    return failures;
}
Json resultStack() {
    return Json::parse(R"({"id":"result_stack","unit":"m","outline":{"box":[0,0,0.02,0.02]},
        "symmetry":"none","package_type":"FCBGA","layers":[
        {"name":" Base ","material":"Organic_EQ","thickness":0.0012345678901234567,
         "kind":"Homogenized","n_elem_min":2,"grading":1},
        {"name":"tOP","material":"Si_mixed","thickness":0.00023456789012345678,
         "kind":"Explicit","n_elem_min":2,"grading":1}]})");
}
void requireRows(LayerModel* model, const Json& stack) {
    const auto& layers = stack.at("layers");
    require(model->rowCount() == static_cast<int>(layers.size()),
            qPrintable(QString("result stack row count: expected %1, got %2")
                           .arg(layers.size())
                           .arg(model->rowCount())));
    for (int row = 0; row < model->rowCount(); ++row) {
        const auto& layer = layers.at(row);
        require(model->index(row, LayerModel::Name).data().toString().toStdString() ==
                    layer.at("name").as<std::string>(),
                "stack name preserves case and whitespace");
        require(model->index(row, LayerModel::Material).data().toString().toStdString() ==
                    layer.get_value_or<std::string>("material", ""),
                "stack material matches JSON");
        // This is a display transport check: the brief requires the identical parsed double.
        require(model->index(row, LayerModel::Thickness).data().toDouble() ==
                    layer.at("thickness").as<double>(),
                "stack thickness preserves the parsed double exactly");
    }
}
StackEditor* stackEditor(MainWindow& window) {
    auto* editor = window.findChild<StackEditor*>();
    require(editor != nullptr, "existing StackEditor is installed");
    return editor;
}
ResultControls* resultControls(MainWindow& window) {
    // ResultControls is a QWidget without Q_OBJECT; use C++ RTTI, not Qt metaobject casts.
    for (auto* widget : window.findChildren<QWidget*>())
        if (auto* controls = dynamic_cast<ResultControls*>(widget))
            return controls;
    return nullptr;
}
QByteArray readExportPng(const QString& path) {
    require(QFileInfo::exists(path) && QFileInfo(path).size() > 0,
            "export PNG exists and is nonempty");
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "read exported PNG");
    return file.readAll();
}
QByteArray exportWatermark(const QByteArray& bytes) {
    require(bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a")), "PNG signature");
    bool found = false;
    QByteArray value;
    for (qsizetype pos = 8; pos < bytes.size();) {
        require(bytes.size() - pos >= 12, "PNG chunk header and CRC bounds");
        quint32 length = 0;
        for (int i = 0; i < 4; ++i)
            length = (length << 8) | static_cast<unsigned char>(bytes[pos + i]);
        require(length <= static_cast<quint64>(bytes.size() - pos - 12), "PNG chunk bounds");
        if (bytes.mid(pos + 4, 4) == "tEXt") {
            const auto text = bytes.mid(pos + 8, length);
            const auto separator = text.indexOf('\0');
            if (separator >= 0 && text.left(separator) == "chipcae.watermark") {
                require(!found, "exactly one chipcae.watermark tEXt chunk");
                found = true;
                value = text.mid(separator + 1);
            }
        }
        pos += static_cast<qsizetype>(length) + 12;
    }
    require(found, "missing chipcae.watermark tEXt chunk");
    return value;
}
QPushButton* exportPngButton(MainWindow& window) {
    auto* controls = resultControls(window);
    require(controls != nullptr, "export result controls exist");
    QList<QPushButton*> matches;
    for (auto* button : controls->findChildren<QPushButton*>())
        if (button->text() == QStringLiteral("导出 PNG"))
            matches.append(button);
    require(matches.size() == 1, "exactly one button titled 导出 PNG");
    return matches.front();
}
int exportPngAcceptance(const QString& samples) {
    int failures = 0;
    const auto run = [&](const QString& name, auto test) {
        try {
            test();
            std::cout << "PASS export PNG: " << name.toStdString() << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL export PNG: " << name.toStdString() << ": " << e.what() << '\n';
        }
    };
    const bool nativeDialogsDisabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    run("export PNG button routes through captureResults", [&] {
        QTemporaryDir temp;
        require(temp.isValid(), "export PNG temporary directory");
        const auto packA = temp.filePath("mock");
        const auto packB = temp.filePath("precomputed");
        const auto packC = temp.filePath("real");
        for (const auto& pack : {packA, packB, packC})
            copyResults(samples + "/default", pack);
        require(!QFileInfo::exists(packA + "/provenance.json"), "MOCK fixture has no provenance");
        const auto writeProvenance = [&](const QString& pack, const QString& source) {
            writeBytes(pack + "/provenance.json",
                       QJsonDocument(QJsonObject{{"schema", "chipcae.provenance/0.1"},
                                                 {"source", source},
                                                 {"generated_at", "2026-12-01T00:00:00Z"}})
                           .toJson());
        };
        writeProvenance(packB, "precomputed");
        writeProvenance(packC, "real");
        const auto clickExport =
            [&](MainWindow& window, const QString& png, const QByteArray& expected) {
                auto* button = exportPngButton(window);
                window.setProperty("exportScreenshotPath", png);
                // The unfixed button ignores the property and opens a modal dialog. Drive that
                // real path too, so RED reports missing metadata rather than a modal timeout.
                bool openedDialog = false;
                QTimer dialogDriver;
                QObject::connect(&dialogDriver, &QTimer::timeout, &dialogDriver, [&] {
                    for (auto* widget : QApplication::topLevelWidgets()) {
                        if (auto* dialog = qobject_cast<QFileDialog*>(widget);
                            dialog && dialog->isVisible()) {
                            openedDialog = true;
                            if (auto* edit = dialog->findChild<QLineEdit*>("fileNameEdit")) {
                                edit->setText(png);
                                QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
                            } else {
                                dialog->reject();
                            }
                        }
                    }
                });
                dialogDriver.start(10);
                button->click();
                dialogDriver.stop();
                const auto bytes = readExportPng(png);
                require(exportWatermark(bytes) == expected, "button watermark UTF-8 equality");
                require(window.property("exportScreenshotPath").toString().isEmpty(),
                        "exportScreenshotPath is consumed and cleared");
                require(!openedDialog, "nonempty exportScreenshotPath bypasses the file dialog");
                return bytes;
            };
        MainWindow window;
        require(window.openResultsPath(packA + "/manifest.json"), "open MOCK export results");
        const auto pngA = temp.filePath("mock.png");
        const auto firstBytes = clickExport(window, pngA, QByteArray("MOCK"));
        MainWindow precomputedWindow;
        require(precomputedWindow.openResultsPath(packB + "/manifest.json"),
                "open precomputed export results");
        clickExport(
            precomputedWindow, temp.filePath("precomputed.png"), QStringLiteral("预计算").toUtf8());
        MainWindow realWindow;
        require(realWindow.openResultsPath(packC + "/manifest.json"), "open real export results");
        clickExport(realWindow, temp.filePath("real.png"), QByteArray{});
        require(window.openResultsPath(packB + "/manifest.json"),
                "reopen with precomputed results");
        const auto reopenedBytes =
            clickExport(window, temp.filePath("reopened.png"), QStringLiteral("预计算").toUtf8());
        require(readExportPng(pngA) == firstBytes, "reopened export preserves all first PNG bytes");
        const auto pngMenu = temp.filePath("menu.png");
        require(window.captureResults(pngMenu), "menu captureResults succeeds");
        require(exportWatermark(readExportPng(pngMenu)) == exportWatermark(reopenedBytes),
                "menu and button watermark bytes match for the same results");
    });
    run("export PNG appends a suffix only when the selected path has none", [&] {
        QTemporaryDir temp;
        require(temp.isValid(), "export suffix temporary directory");
        const auto pack = temp.filePath("results");
        copyResults(samples + "/default", pack);
        MainWindow window;
        require(window.openResultsPath(pack + "/manifest.json"), "open export suffix results");
        auto* button = exportPngButton(window);
        const struct {
            const char* selected;
            const char* expected;
        } paths[] = {{"bare", "bare.png"},
                     {"existing.png", "existing.png"},
                     {"existing.custom", "existing.custom"}};
        for (const auto& path : paths) {
            const auto selected = temp.filePath(path.selected);
            const auto expected = temp.filePath(path.expected);
            window.setProperty("exportScreenshotPath", selected);
            button->click();
            require(QFileInfo::exists(expected), "export adds .png only for a suffixless path");
            require(exportWatermark(readExportPng(expected)) == "MOCK",
                    "normalized export path retains the watermark");
            require(!QFileInfo::exists(expected + ".png"), "export does not duplicate the suffix");
            if (selected != expected)
                require(!QFileInfo::exists(selected), "export does not leave a suffixless file");
            require(window.property("exportScreenshotPath").toString().isEmpty(),
                    "suffix normalization consumes the export path property");
        }
        const auto selected = temp.filePath("dialog-bare");
        bool sawDialog = false;
        QTimer dialogDriver;
        QObject::connect(&dialogDriver, &QTimer::timeout, &dialogDriver, [&] {
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (auto* dialog = qobject_cast<QFileDialog*>(widget);
                    dialog && dialog->isVisible()) {
                    sawDialog = true;
                    // selectFile() can leave the focused filename field empty on a visible dialog.
                    if (auto* edit = dialog->findChild<QLineEdit*>("fileNameEdit")) {
                        edit->setText(selected);
                        QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
                    } else {
                        dialog->reject();
                    }
                }
            }
        });
        dialogDriver.start(10);
        QTimer watchdog;
        watchdog.setSingleShot(true);
        QObject::connect(&watchdog, &QTimer::timeout, &watchdog, [] {
            for (auto* widget : QApplication::topLevelWidgets())
                if (auto* dialog = qobject_cast<QDialog*>(widget); dialog && dialog->isVisible())
                    dialog->reject();
        });
        watchdog.start(5000);
        button->click();
        dialogDriver.stop();
        const bool returnedBeforeWatchdog = watchdog.isActive();
        watchdog.stop();
        require(returnedBeforeWatchdog, "save dialog accepts the filename before the watchdog");
        require(sawDialog, "empty property opens the export save dialog");
        require(QFileInfo::exists(selected + ".png"), "dialog bare filename gets a .png suffix");
        require(!QFileInfo::exists(selected), "dialog export does not leave a suffixless file");
        require(exportWatermark(readExportPng(selected + ".png")) == "MOCK",
                "dialog export retains the watermark");
    });
    run("empty export path and cancelled dialog leave no output or error popup", [&] {
        QTemporaryDir temp;
        require(temp.isValid(), "cancel export temporary directory");
        const auto pack = temp.filePath("results");
        copyResults(samples + "/default", pack);
        const auto output = temp.filePath("output");
        require(QDir().mkpath(output), "create empty export directory");
        MainWindow window;
        require(window.openResultsPath(pack + "/manifest.json"), "open cancel export results");
        auto* button = exportPngButton(window);
        window.setProperty("exportScreenshotPath", QString{});
        const auto before = QDir(output).entryList(QDir::AllEntries | QDir::Hidden);
        bool sawDialog = false, correctTitle = false, correctFilter = false, sawError = false;
        QTimer dialogDriver;
        QObject::connect(&dialogDriver, &QTimer::timeout, &dialogDriver, [&] {
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (!widget->isVisible())
                    continue;
                if (auto* dialog = qobject_cast<QFileDialog*>(widget)) {
                    sawDialog = true;
                    correctTitle = dialog->windowTitle() == QStringLiteral("导出截图");
                    correctFilter = dialog->nameFilters() == QStringList{"PNG (*.png)"};
                    dialog->setDirectory(output);
                    dialog->reject();
                } else if (auto* error = qobject_cast<QMessageBox*>(widget)) {
                    sawError = true;
                    error->reject();
                }
            }
        });
        dialogDriver.start(10);
        button->click();
        QApplication::processEvents();
        dialogDriver.stop();
        require(sawDialog && correctTitle && correctFilter,
                "empty property opens 导出截图 dialog with PNG (*.png) filter");
        require(QDir(output).entryList(QDir::AllEntries | QDir::Hidden) == before,
                "cancel export preserves output directory entries");
        require(!sawError, "cancel export does not show an error popup");
        require(window.property("exportScreenshotPath").toString().isEmpty(),
                "cancel export leaves the path empty");
    });
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDialogsDisabled);
    return failures;
}
int resultsStackAcceptance(const QString& samples) {
    int failures = 0;
    const auto run = [&](const QString& name, auto test) {
        try {
            test();
            std::cout << "PASS results stack: " << name.toStdString() << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL results stack: " << name.toStdString() << ": " << e.what() << '\n';
        }
    };
    QTemporaryDir temp;
    require(temp.isValid(), "results acceptance temporary directory");
    const auto pack = temp.filePath("with-stack");
    copyResults(samples + "/viewer_mixed", pack);
    const auto stack = resultStack();
    writeBytes(pack + "/stackup.json", QByteArray::fromStdString(stack.to_string()));
    const auto manifest = pack + "/manifest.json";
    run("result-only rows and document isolation", [&] {
        MainWindow window;
        auto* editor = stackEditor(window);
        const auto before = window.document()->toJson();
        const auto beforeStack = window.document()->stackJson();
        const auto stale = editor->previewStale();
        const auto displayStale = window.previewDisplayStale();
        int invalidated = 0;
        QObject::connect(editor, &StackEditor::previewInvalidated, &window, [&] { ++invalidated; });
        require(window.lastOpenResultsStackFillMs() == -1, "initial stack fill time is -1");
        require(window.openResultsPath(manifest), "open result-only pack");
        requireRows(editor->model(), stack);
        require(editor->isReadOnly(), "result-only stack is read-only");
        require(!window.caseIsOpen(), "result display is not an open case");
        require(!window.document()->isDirty() && window.document()->toJson() == before &&
                    window.document()->stackJson() == beforeStack,
                "result display does not mutate or dirty CaseDocument");
        require(editor->previewStale() == stale && window.previewDisplayStale() == displayStale &&
                    invalidated == 0,
                "result display leaves preview state and signals untouched");
        require(!window.submitCurrentCase(), "result-only submit remains rejected");
        require(!window.previewMesh("missing-preview-program", {}),
                "result-only preview remains rejected");
        require(window.lastOpenResultsStackFillMs() >= 0, "successful stack fill records time");
    });
    run("timing on success and early failure", [&] {
        MainWindow window;
        require(window.lastOpenResultsStackFillMs() == -1, "timer initially unset");
        require(!window.openResultsPath(temp.filePath("missing/manifest.json")),
                "missing results rejected");
        require(window.lastOpenResultsStackFillMs() >= 0, "early failure records stack fill time");
        require(window.openResultsPath(manifest), "open timed result");
        require(window.lastOpenResultsStackFillMs() >= 0,
                "successful open records stack fill time");
    });
    run("existing case keeps every cell and editability", [&] {
        MainWindow window;
        require(
            window.openCase(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json"),
            "open case before result");
        auto* editor = stackEditor(window);
        const auto before = window.document()->toJson();
        const auto beforeStack = window.document()->stackJson();
        const auto dirty = window.document()->isDirty();
        const auto stale = editor->previewStale();
        QList<QVariant> cells;
        for (int row = 0; row < editor->model()->rowCount(); ++row)
            for (int col = 0; col < editor->model()->columnCount(); ++col)
                cells << editor->model()->index(row, col).data();
        int invalidated = 0;
        QObject::connect(editor, &StackEditor::previewInvalidated, &window, [&] { ++invalidated; });
        require(window.openResultsPath(manifest), "open results after case");
        requireRows(editor->model(), beforeStack);
        QList<QVariant> afterCells;
        for (int row = 0; row < editor->model()->rowCount(); ++row)
            for (int col = 0; col < editor->model()->columnCount(); ++col)
                afterCells << editor->model()->index(row, col).data();
        require(afterCells == cells, "all case cells survive result open");
        require(window.caseIsOpen() && !editor->isReadOnly() &&
                    (editor->model()->flags(editor->model()->index(0, 0)) & Qt::ItemIsEditable),
                "case remains open and editable");
        require(window.document()->toJson() == before && window.document()->isDirty() == dirty &&
                    editor->previewStale() == stale && invalidated == 0,
                "case and preview unchanged by results");
    });
    run("document stack without case path takes priority", [&] {
        MainWindow window;
        require(window.loadHandwrittenStack(), "load handwritten case stack");
        const auto before = window.document()->stackJson();
        require(window.openResultsPath(manifest), "open result after handwritten stack");
        requireRows(stackEditor(window)->model(), before);
        require(!stackEditor(window)->isReadOnly() && window.document()->stackJson() == before,
                "handwritten stack remains editable and unchanged");
    });
    run("result to empty result clears old rows", [&] {
        MainWindow window;
        require(window.openResultsPath(manifest), "open populated results");
        requireRows(stackEditor(window)->model(), stack);
        require(window.openResultsPath(samples + "/viewer_mixed/manifest.json"),
                "open result without stackup");
        require(stackEditor(window)->model()->rowCount() == 0, "no stale result rows");
        stackEditor(window)->setReadOnly(false);
        require(stackEditor(window)->isReadOnly() && !stackEditor(window)->actionsAllowed(),
                "empty replacement remains read-only");
        require(!window.caseIsOpen() && !window.document()->isDirty(),
                "empty result stays result-only");
    });
    run("result to case restores editable document rows", [&] {
        MainWindow window;
        require(window.openResultsPath(manifest), "open results before case");
        require(
            window.openCase(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json"),
            "open case after result");
        auto* editor = stackEditor(window);
        requireRows(editor->model(), window.document()->stackJson());
        require(
            window.caseIsOpen() && !editor->isReadOnly() &&
                editor->model()->setData(editor->model()->index(0, LayerModel::Name), "renamed"),
            "case editing restored after results");
    });
    run("failed result open preserves existing rows", [&] {
        MainWindow window;
        require(window.openResultsPath(manifest), "open results before failed replacement");
        require(!window.openResultsPath(temp.filePath("absent.json")), "replacement fails");
        requireRows(stackEditor(window)->model(), stack);
        require(stackEditor(window)->isReadOnly(),
                "failed replacement keeps read-only result stack");
    });
    const auto chineseFormLabels = [&](const QString& resultManifest) {
        MainWindow window;
        require(window.openResultsPath(resultManifest), "open result for controls");
        auto* controls = resultControls(window);
        require(controls != nullptr, "result controls installed");
        auto* form = qobject_cast<QFormLayout*>(controls->layout());
        require(form != nullptr, "controls form layout");
        QComboBox *field = nullptr, *layer = nullptr;
        for (auto* combo : controls->findChildren<QComboBox*>()) {
            if (combo->itemText(0) == QStringLiteral("温度"))
                field = combo;
            else if (combo->count() && combo->itemData(0).isValid() &&
                     combo->itemData(0).toInt() == 0 &&
                     (combo->itemText(0) == QStringLiteral("全部层") ||
                      combo->itemText(0) == "All layers"))
                layer = combo;
        }
        require(field && layer, "field and layer controls found by role");
        const auto label = [&](QWidget* widget) {
            auto* text = qobject_cast<QLabel*>(form->labelForField(widget));
            require(text != nullptr, "form field has a label");
            return text->text();
        };
        require(label(field) == QStringLiteral("字段"), "field label is 字段");
        require(label(layer) == QStringLiteral("叠层"), "layer label is 叠层");
        QDoubleSpinBox* scale = nullptr;
        for (auto* spin : controls->findChildren<QDoubleSpinBox*>())
            if (spin->decimals() == 6 && spin->value() == 1)
                scale = spin;
        require(scale && label(scale) == QStringLiteral("翘曲放大系数"), "warpage scale label");
        require(layer->itemText(0) == QStringLiteral("全部层") && layer->itemData(0).toInt() == 0,
                "all-layers item and data");
        const QStringList expectedFields{QStringLiteral("温度"),
                                         QStringLiteral("位移幅值"),
                                         QStringLiteral("翘曲"),
                                         QStringLiteral("叠层"),
                                         QStringLiteral("材料")};
        require(field->count() == expectedFields.size(), "exactly five field choices");
        for (int i = 0; i < field->count(); ++i)
            require(field->itemText(i) == expectedFields[i], "Chinese field choices in order");

        QStringList formLabels, planeLabels;
        for (int row = 0; row < form->rowCount(); ++row) {
            auto* item = form->itemAt(row, QFormLayout::FieldRole);
            if (!item || !item->widget() || !form->labelForField(item->widget()))
                continue;
            const auto text = label(item->widget());
            formLabels << text;
            auto* spin = qobject_cast<QDoubleSpinBox*>(item->widget());
            if (spin && spin->decimals() == 9)
                planeLabels << text;
        }
        // Report every missing translation even when the first form label is still English.
        QStringList labelFailures;
        const auto expectLabel = [&](bool value, const QString& message) {
            if (!value)
                labelFailures << message;
        };
        for (const auto& text : {QStringLiteral("单元编号"), QStringLiteral("步")})
            expectLabel(formLabels.count(text) == 1,
                        QStringLiteral("exactly one form label: %1").arg(text));
        const QStringList expectedPlaneLabels{QStringLiteral("原点 x"),
                                              QStringLiteral("原点 y"),
                                              QStringLiteral("原点 z"),
                                              QStringLiteral("法向 x"),
                                              QStringLiteral("法向 y"),
                                              QStringLiteral("法向 z")};
        expectLabel(planeLabels.size() == 6, "exactly six plane inputs");
        expectLabel(planeLabels == expectedPlaneLabels,
                    "Chinese origin and normal labels in layout order");
        for (const auto& text : expectedPlaneLabels)
            expectLabel(formLabels.count(text) == 1,
                        QStringLiteral("exactly one form label: %1").arg(text));
        for (const auto& text : {"elem_gid",
                                 "Step",
                                 "Origin x",
                                 "Origin y",
                                 "Origin z",
                                 "Normal x",
                                 "Normal y",
                                 "Normal z"})
            expectLabel(formLabels.count(text) == 0,
                        QString("obsolete form label absent: %1").arg(text));

        QStringList checkTexts;
        for (auto* check : controls->findChildren<QCheckBox*>())
            checkTexts << check->text();
        for (const auto& text :
             {QStringLiteral("显示空洞单元"), QStringLiteral("剖切（正半空间）")})
            expectLabel(checkTexts.count(text) == 1,
                        QStringLiteral("exactly one checkbox: %1").arg(text));
        for (const auto& text : {"Show void cells", "Clip (positive half-space)"})
            expectLabel(checkTexts.count(text) == 0,
                        QString("obsolete checkbox absent: %1").arg(text));

        QStringList buttonTexts;
        for (auto* button : controls->findChildren<QPushButton*>())
            buttonTexts << button->text();
        expectLabel(buttonTexts.count(QStringLiteral("导出 PNG")) == 1,
                    "exactly one 导出 PNG button");
        expectLabel(buttonTexts.count("Export PNG") == 0, "obsolete Export PNG button absent");
        require(labelFailures.isEmpty(), qPrintable(labelFailures.join('\n')));
    };
    run("Chinese form labels", [&] { chineseFormLabels(manifest); });
    run("Chinese form labels without void cells",
        [&] { chineseFormLabels(samples + "/temporal.json"); });
    run("Chinese screenshot dialog caption", [&] {
        // Lock the caption argument without opening a modal file dialog on offscreen platforms.
        QFile source(QString(CHIPCAE_REPOSITORY) + "/desktop/viewer/ResultControls.cpp");
        require(source.open(QIODevice::ReadOnly), "read result controls for dialog caption");
        const auto text = QString::fromUtf8(source.readAll());
        const QRegularExpression call(QStringLiteral(
            R"re(QFileDialog::getSaveFileName\s*\(\s*this\s*,\s*(QStringLiteral\("[^"]*"\)|"[^"]*")\s*,\s*\{\s*\}\s*,\s*(?:QStringLiteral\()?"([^"]*)"\)?\s*\))re"));
        const auto match = call.match(text);
        require(match.hasMatch(), "save dialog call and literal arguments found");
        require(match.captured(2) == QStringLiteral("PNG (*.png)"), "PNG filter preserved");
        require(match.captured(1) == QStringLiteral("QStringLiteral(\"导出截图\")"),
                "save dialog caption is QStringLiteral(导出截图)");
        require(!text.contains(QStringLiteral("\"Export screenshot\"")),
                "obsolete Export screenshot caption absent");
    });
    run("layer dropdown consumes fallback names in order", [&] {
        MainWindow window;
        require(window.openResultsPath(manifest), "open unnamed pack with stack");
        auto* controls = resultControls(window);
        require(controls != nullptr, "fallback controls present");
        QComboBox* layer = nullptr;
        auto* form = qobject_cast<QFormLayout*>(controls->layout());
        require(form != nullptr, "fallback controls form");
        for (auto* combo : controls->findChildren<QComboBox*>()) {
            auto* label = qobject_cast<QLabel*>(form->labelForField(combo));
            if (label && (label->text() == QStringLiteral("叠层") || label->text() == "Layer"))
                layer = combo;
        }
        require(layer && layer->count() == 3, "layer dropdown includes two fallback names");
        for (int row = 0; row < 2; ++row)
            require(layer->itemText(row + 1).toStdString() ==
                            stack.at("layers").at(row).at("name").as<std::string>() &&
                        layer->itemData(row + 1).toInt() == row + 1,
                    "fallback dropdown name and 1-based data");
    });
    for (const auto& name : {"missing",
                             "empty",
                             "corrupt",
                             "array",
                             "no-layers",
                             "empty-layers",
                             "wrong-layers",
                             "wrong-row",
                             "wrong-name",
                             "wrong-thickness",
                             "wrong-material",
                             "absolute",
                             "parent",
                             "symlink",
                             "specified-missing",
                             "relative"}) {
        run(QString("stack path and JSON: ") + name, [&] {
            const auto target = temp.filePath(name);
            copyResults(samples + "/viewer_mixed", target);
            QFile file(target + "/manifest.json");
            require(file.open(QIODevice::ReadOnly), "read manifest for path fixture");
            auto m = QJsonDocument::fromJson(file.readAll()).object();
            file.close();
            const auto valid = QByteArray::fromStdString(stack.to_string());
            const QMap<QString, QByteArray> invalid{
                {"empty", ""},
                {"corrupt", "{"},
                {"array", "[]"},
                {"no-layers", "{}"},
                {"empty-layers", "{\"layers\":[]}"},
                {"wrong-layers", "{\"layers\":3}"},
                {"wrong-row", "{\"layers\":[3]}"},
                {"wrong-name", "{\"layers\":[{\"name\":3,\"thickness\":0.1}]}"},
                {"wrong-thickness", "{\"layers\":[{\"name\":\"x\",\"thickness\":[]}]}"},
                {"wrong-material",
                 "{\"layers\":[{\"name\":\"x\",\"thickness\":0.1,\"material\":{}}]}"}};
            if (invalid.contains(name))
                writeBytes(target + "/stackup.json", invalid.value(name));
            if (QString(name) == "relative") {
                m["stackup"] = "Nested/StackUP.json";
                writeBytes(target + "/Nested/StackUP.json", valid);
                writeBytes(target + "/stackup.json", "{}");
            } else if (QString(name) == "absolute" || QString(name) == "parent" ||
                       QString(name) == "symlink" || QString(name) == "specified-missing") {
                writeBytes(temp.filePath("outside.json"), valid);
                // A valid default must not mask an explicitly invalid manifest path.
                writeBytes(target + "/stackup.json", valid);
                if (QString(name) == "absolute")
                    m["stackup"] = temp.filePath("outside.json");
                else if (QString(name) == "parent")
                    m["stackup"] = "../outside.json";
                else if (QString(name) == "specified-missing")
                    m["stackup"] = "absent.json";
                else {
                    require(QFile::link(temp.filePath("outside.json"), target + "/escape.json"),
                            "create escaping stackup symlink");
                    m["stackup"] = "escape.json";
                }
            }
            writeBytes(target + "/manifest.json", QJsonDocument(m).toJson());
            MainWindow window;
            require(window.openResultsPath(target + "/manifest.json"),
                    "invalid stack does not reject results");
            require(!window.caseIsOpen() && !window.document()->isDirty(),
                    "path test preserves document");
            if (QString(name) == "relative")
                requireRows(stackEditor(window)->model(), stack);
            else {
                auto* editor = stackEditor(window);
                require(editor->model()->rowCount() == 0,
                        "invalid or absent stack gives zero rows");
                editor->setReadOnly(false);
                require(editor->isReadOnly() && !editor->actionsAllowed(),
                        "invalid or absent stack remains result-only and read-only");
                require(window.openCase(QString(CHIPCAE_REPOSITORY) +
                                        "/schema/examples/fcbga_demo.case.json"),
                        "open case after invalid or absent result stack");
                require(!editor->isReadOnly() && editor->model()->rowCount() == 3 &&
                            editor->model()->setData(editor->model()->index(0, LayerModel::Name),
                                                     "restored"),
                        "case loading restores editing after no-stack results");
            }
        });
    }
    for (const auto& entry :
         {qMakePair("CHIPCAE_S1", QStringList{"substrate", "die_attach", "Si"}),
          qMakePair("CHIPCAE_S1B", QStringList{"substrate", "die_attach", "Si"}),
          qMakePair("CHIPCAE_DEMO_GATE", QStringList{"substrate", "bump_eq", "die_layer"})}) {
        const auto path = qEnvironmentVariable(entry.first);
        if (path.isEmpty() || !QFileInfo::exists(path)) {
            std::cout << "SKIP official results stack: " << entry.first << " is unavailable\n";
            continue;
        }
        run(entry.first, [&] {
            const auto manifestPath =
                QFileInfo(path).isDir() ? QDir(path).filePath("manifest.json") : path;
            QFile manifestFile(manifestPath);
            require(manifestFile.open(QIODevice::ReadOnly), "read official manifest");
            const auto manifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
            QFile stackFile(QFileInfo(manifestPath)
                                .dir()
                                .filePath(manifest.value("stackup").toString("stackup.json")));
            require(stackFile.open(QIODevice::ReadOnly), "read official stackup");
            const auto officialStack = Json::parse(stackFile.readAll().toStdString());
            MainWindow window;
            require(window.openResultsPath(manifestPath), "open optional official results");
            auto* model = stackEditor(window)->model();
            requireRows(model, officialStack);
            require(model->rowCount() == 3, "official stack has three layers");
            for (int row = 0; row < 3; ++row)
                require(model->index(row, LayerModel::Name).data().toString() == entry.second[row],
                        "official stack layer order");
        });
    }
    return failures;
}
} // namespace

void newProjectAcceptance(MainWindow& window) {
    QAction* create = nullptr;
    for (auto* action : window.findChildren<QAction*>())
        if (action->objectName() == "newProjectAction")
            create = action;
    require(create, "missing New Project action");
    QTemporaryDir project;
    require(project.isValid(), "new project directory");
    auto choose = [&] {
        QTimer::singleShot(0, [&] {
            auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            require(dialog, "project directory chooser");
            dialog->setDirectory(project.path());
            QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
        });
        create->trigger();
    };
    choose();
    QFile identity(project.filePath(".chipcae/identity/project.json"));
    require(identity.open(QIODevice::ReadOnly), "new project identity written");
    const auto original = identity.readAll();
    identity.close();
    require(!QJsonDocument::fromJson(original).object().value("project_id").toString().isEmpty(),
            "real project identity readable");
    choose();
    require(identity.open(QIODevice::ReadOnly), "existing identity readable");
    require(identity.readAll() == original, "existing identity not overwritten");
    QTemporaryDir legacy;
    require(legacy.isValid(), "legacy project directory");
    require(window.openCase(QString(CHIPCAE_REPOSITORY) + "/schema/examples/fcbga_demo.case.json"),
            "legacy document ready");
    require(window.saveCase(legacy.filePath("case.json")), "legacy save");
    require(window.openCase(legacy.filePath("case.json")), "legacy reopen");
    require(window.saveCase(legacy.filePath("another.json")), "legacy save as");
    require(!QFileInfo::exists(legacy.filePath(".chipcae/identity")),
            "open/save/save as do not initialize legacy project");
}

int main(int argc, char** argv) {
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    int failures = 0;
    try {
        require(argc > 1, "result samples argument required");
        {
            MainWindow newProjectWindow;
            newProjectAcceptance(newProjectWindow);
        }
        MainWindow w;
        QStringList actions;
        for (auto* action : w.findChildren<QAction*>())
            actions << action->text();
        auto text = actions.join('\n');
        require(text.contains("Import ECAD"), "missing Import ECAD action");
        require(text.contains("Open Results"), "missing Open Results action");
        require(text.contains("handwritten", Qt::CaseInsensitive), "missing handwritten action");
        wiring(w, QString::fromLocal8Bit(argv[1]));
        selectableEcadFilters(w);
        assemblyWiring(w);
        std::cout << "window wiring checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        ++failures;
    }
    failures += convectionDefaultAcceptance();
    if (argc > 1) {
        failures += resultsStackAcceptance(QString::fromLocal8Bit(argv[1]));
        failures += resultsErrorAcceptance(QString::fromLocal8Bit(argv[1]));
        failures += exportPngAcceptance(QString::fromLocal8Bit(argv[1]));
    }
    return failures ? 1 : 0;
}
