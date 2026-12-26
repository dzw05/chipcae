#include "FormalComparison.hpp"
#include "MainWindow.hpp"
#include "ResultView.hpp"

#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QLabel>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QVTKOpenGLNativeWidget.h>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <vtkPropCollection.h>
#include <vtkRenderWindow.h>
#include <vtkRenderer.h>
#include <vtkRendererCollection.h>
#include <vtkScalarBarActor.h>
#include <vtkScalarsToColors.h>
int main(int argc, char** argv) {
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    for (const auto* name : {"CHIPCAE_EXPECT_FIELD_SHA",
                             "CHIPCAE_EXPECT_INPUT_SHA",
                             "CHIPCAE_EXPECT_PRODUCER_HEAD",
                             "CHIPCAE_PRODUCER_HEAD",
                             "CHIPCAE_NATIVE_INPUT",
                             "CHIPCAE_NATIVE_LABEL"})
        qunsetenv(name);
    MainWindow window;
    if (argc > 2 && QString::fromLocal8Bit(argv[1]) == "--conflict") {
        using namespace chipcae::screen_compare::internal;
        using namespace chipcae::desktop::internal;
        std::ifstream fixture(argv[2]);
        const std::string raw{std::istreambuf_iterator<char>(fixture), {}};
        auto request = parse(raw).at(0).at("request");
        QTemporaryDir temp;
        if (!temp.isValid())
            return 22;
        const auto work = temp.path().toStdString();
        for (auto id : {"R01", "R02"})
            std::ofstream(std::filesystem::path(work) / (std::string(id) + ".bin")) << "abc";
        Json snapshot(request.at("source"));
        auto source = std::make_shared<SyntheticSource>(snapshot, work);
        request["output_dir"] = work + "/store";
        const auto first = run_request(request, *source);
        if (first.contains("diagnostics"))
            return 23;
        request["cost_refs"] = array({"conflict-probe"});
        bindFormalComparison(window,
                             std::make_shared<FormalComparison>(FormalComparison{request, source}));
        window.findChild<QAction*>("formalResultEntry")->trigger();
        const auto message = window.property("formalResultEntryMessage").toString();
        const bool rejected = window.property("formalResultRejected").toBool();
        std::cout << "formalResultRejected=" << rejected << " message=" << message.toStdString()
                  << '\n';
        return rejected && !message.contains(QStringLiteral("已保存")) &&
                       message.contains(QStringLiteral("拒绝"))
                   ? 0
                   : 24;
    }
    if (argc > 1 && QString::fromLocal8Bit(argv[1]) == "--missing-pair") {
        using namespace chipcae::screen_compare::internal;
        using namespace chipcae::desktop::internal;
        class Source final : public ResultSource {
            Json snapshot_{object({})};
            bool missing_;

        public:
            explicit Source(bool missing) : missing_(missing) {}
            const Json& snapshot() const override { return snapshot_; }
            Json resolve(std::string_view, std::string_view) const override {
                return missing_ ? object({})
                                : object({{"result_id", "wrong"},
                                          {"design_id", "D"},
                                          {"native_mesh_sig", std::string(64, 'a')},
                                          {"method", "M"},
                                          {"read_method", "R"}});
            }
        };
        int failures = 0;
        for (const auto* category :
             {"no-result", "missing-side", "wrong-source", "missing-identity", "missing-source"}) {
            Value request = object({{"op", "compare"}, {"left", "L"}, {"right", "R"}});
            std::shared_ptr<const ResultSource> source =
                std::make_shared<Source>(std::string(category) == "missing-identity");
            if (std::string(category) == "missing-source")
                source.reset();
            if (std::string(category) == "no-result")
                bindFormalComparison(window, {});
            else {
                if (std::string(category) == "missing-side")
                    request.erase("right");
                bindFormalComparison(
                    window, std::make_shared<FormalComparison>(FormalComparison{request, source}));
            }
            window.findChild<QAction*>("formalResultEntry")->trigger();
            bool rejected = window.property("formalResultRejected").toBool();
            std::cout << (rejected ? "PASS: " : "FAIL: ") << category << " product action "
                      << window.property("formalResultEntryMessage").toString().toStdString()
                      << '\n';
            failures += !rejected;
        }
        return failures ? 21 : 0;
    }
    if (!window.openResultsPath(QStringLiteral(NATIVE_FIXTURE)))
        return 2;
    auto* view = window.findChild<chipcae::desktop::ResultView*>();
    if (!view)
        return 13;
    chipcae::desktop::NativeFieldSession native;
    if (!native.open(QStringLiteral(NATIVE_FIXTURE)))
        return 14;
    auto checkColorbar = [&] {
        auto* props = view->renderWindow()->GetRenderers()->GetFirstRenderer()->GetViewProps();
        props->InitTraversal();
        vtkScalarBarActor* bar = nullptr;
        while (auto* prop = props->GetNextProp())
            if (auto* candidate = vtkScalarBarActor::SafeDownCast(prop))
                bar = candidate;
        if (!bar || QString::fromUtf8(bar->GetTitle()) != "T (K)" || !bar->GetDrawTickLabels())
            return false;
        const auto bounds =
            std::minmax_element(native.field.temperatures.begin(), native.field.temperatures.end());
        const auto* range = bar->GetLookupTable()->GetRange();
        return std::bit_cast<std::uint64_t>(range[0]) ==
                   std::bit_cast<std::uint64_t>(*bounds.first) &&
               std::bit_cast<std::uint64_t>(range[1]) ==
                   std::bit_cast<std::uint64_t>(*bounds.second);
    };
    if (!checkColorbar()) {
        std::cerr << "colorbar must match loaded field bounds bitwise\n";
        return 15;
    }
    // A second synthetic field exercises replacement of the displayed range.
    for (auto& temperature : native.field.temperatures)
        temperature += 17.125;
    view->loadNative(native);
    if (!checkColorbar()) {
        std::cerr << "colorbar must update with replacement field\n";
        return 16;
    }
    if (!window.openResultsPath(QStringLiteral(NATIVE_FIXTURE)))
        return 17;
    auto* label = window.findChild<QLabel*>("sourceLabel");
    if (!label || !label->text().contains(QStringLiteral("原生温场")) ||
        !label->text().contains(QStringLiteral("synthetic-legacy.field")) ||
        !label->text().contains(QStringLiteral("未标注")) ||
        !label->text().contains(QStringLiteral("未比对输入 SHA")) ||
        !label->text().contains(QStringLiteral("生产者头"))) {
        std::cerr << "native source panel missing provenance\n";
        return 1;
    }
    if (!label->text().contains(QStringLiteral("诊断查看，非已签认工程结果，不可进入正式比较")) ||
        !label->text().contains(QStringLiteral("生产者 SHA：未验")) ||
        !label->text().contains(QStringLiteral("输入 SHA：未验")) ||
        !label->text().contains(QStringLiteral("程序调用")))
        return 6;
    if (label->text().contains(QStringLiteral("MOCK")) ||
        label->text().contains(QStringLiteral("叠层为手写模板")))
        return 12;
    // Exercise the actual desktop entry action, including its visible rejection.
    auto* formal = window.findChild<QAction*>("formalResultEntry");
    if (!formal)
        return 7;
    formal->trigger();
    if (!window.property("formalResultRejected").toBool())
        return 8;
    QFile fixture(QStringLiteral(NATIVE_FIXTURE));
    if (!fixture.open(QIODevice::ReadOnly))
        return 3;
    const auto sha =
        QCryptographicHash::hash(fixture.readAll(), QCryptographicHash::Sha256).toHex();
    if (!label->text().contains(QString::fromLatin1(sha)))
        return 4;
    qputenv("CHIPCAE_EXPECT_FIELD_SHA", sha);
    qputenv("CHIPCAE_NATIVE_LABEL", "synthetic caller label");
    qputenv("CHIPCAE_PRODUCER_HEAD", "synthetic producer");
    qputenv("CHIPCAE_EXPECT_PRODUCER_HEAD", "synthetic producer");
    qputenv("CHIPCAE_NATIVE_INPUT", NATIVE_FIXTURE);
    qputenv("CHIPCAE_EXPECT_INPUT_SHA", sha);
    if (!window.openResultsPath(QStringLiteral(NATIVE_FIXTURE)) ||
        !label->text().contains(QStringLiteral("输入 SHA：已验")) ||
        !label->text().contains("synthetic caller label") ||
        !label->text().contains("synthetic producer"))
        return 5;
    formal->trigger();
    if (!window.property("formalResultRejected").toBool())
        return 9;
    qputenv("CHIPCAE_EXPECT_INPUT_SHA", "wrong input hash");
    if (window.openResultsPath(QStringLiteral(NATIVE_FIXTURE)) ||
        !window.property("openResultsErrorText")
             .toString()
             .contains(QStringLiteral("输入 SHA：不符")))
        return 10;
    qputenv("CHIPCAE_EXPECT_INPUT_SHA", sha);
    qputenv("CHIPCAE_EXPECT_PRODUCER_HEAD", "wrong producer");
    if (window.openResultsPath(QStringLiteral(NATIVE_FIXTURE)) ||
        !window.property("openResultsErrorText")
             .toString()
             .contains(QStringLiteral("生产者 SHA：不符")))
        return 11;
    return 0;
}
