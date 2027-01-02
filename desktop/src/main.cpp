#include "DesktopConfig.hpp"
#include "MainWindow.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSurfaceFormat>
#include <QTimer>
#include <QVTKOpenGLNativeWidget.h>
#include <iostream>
#include <stdexcept>
int main(int argc, char** argv) {
    try {
        QStringList args;
        for (int i = 0; i < argc; ++i)
            args.append(QString::fromLocal8Bit(argv[i]));
        chipcae::desktop::DesktopConfig::setCurrent(chipcae::desktop::DesktopConfig::load(args));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    MainWindow window;
    window.show();
    // Automation invokes the same path as File > Open Results, then the actual query button.
    if (!qEnvironmentVariableIsEmpty("CHIPCAE_OPEN_RESULTS") ||
        !qEnvironmentVariableIsEmpty("CHIPCAE_WAIT_MENU")) {
        auto* automation = new QTimer(&window);
        QObject::connect(automation, &QTimer::timeout, &window, [&, automation] {
            if (!qEnvironmentVariableIsEmpty("CHIPCAE_WAIT_MENU") &&
                !window.findChild<QWidget*>("nativeControls"))
                return;
            automation->stop();
            if (qEnvironmentVariableIsEmpty("CHIPCAE_WAIT_MENU") &&
                !window.openResultsPath(qEnvironmentVariable("CHIPCAE_OPEN_RESULTS"))) {
                std::cerr << window.property("openResultsErrorText").toString().toStdString();
                app.exit(2);
                return;
            }
            auto* point = window.findChild<QLineEdit*>("nativePoint");
            if (point) {
                const auto queries =
                    qEnvironmentVariable("CHIPCAE_NATIVE_QUERIES").split(';', Qt::SkipEmptyParts);
                int queryIndex = 0;
                for (const auto& query : queries) {
                    point->setText(query);
                    for (auto* button :
                         window.findChild<QWidget*>("nativeControls")->findChildren<QPushButton*>())
                        button->click();
                    if (queryIndex++ == 0 && !qEnvironmentVariableIsEmpty("CHIPCAE_EXPECT_PROBE")) {
                        const auto expected =
                            qEnvironmentVariable("CHIPCAE_EXPECT_PROBE").split(' ');
                        auto* panel = window.findChild<QWidget*>("nativeControls");
                        const auto peak = qEnvironmentVariable("CHIPCAE_EXPECT_PEAK").split(' ');
                        if (expected.size() != 2 || peak.size() != 2 ||
                            panel->property("probeCell").toULongLong() !=
                                expected[0].toULongLong() ||
                            panel->property("probeKelvin").toDouble() != expected[1].toDouble() ||
                            panel->property("peakCell").toULongLong() != peak[0].toULongLong() ||
                            panel->property("peakKelvin").toDouble() != peak[1].toDouble()) {
                            std::cerr << "binary64 readback mismatch\n";
                            app.exit(4);
                            return;
                        }
                        std::cout << "binary64 exact probe and peak: PASS\n";
                    }
                }
                std::cout << window.findChild<QPlainTextEdit*>("nativeReadings")
                                 ->toPlainText()
                                 .toStdString()
                          << '\n';
            }
            window.resize(1250, 850);
            QTimer::singleShot(1500, &window, [&] {
                const auto shot = qEnvironmentVariable("CHIPCAE_PRODUCT_SHOT");
                if (!shot.isEmpty()) {
                    bool ok = window.grab().save(shot);
                    app.exit(ok ? 0 : 3);
                }
            });
        });
        automation->start(100);
    }
    return app.exec();
}
