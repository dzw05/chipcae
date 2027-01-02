#include "ResultControls.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>
namespace chipcae::desktop {
QWidget* nativeResultControls(std::shared_ptr<NativeFieldSession> session, QWidget* parent) {
    auto* panel = new QWidget(parent);
    panel->setProperty("peakCell", qulonglong(session->field.peak()));
    panel->setProperty("peakKelvin", session->field.temperatures[session->field.peak()]);
    auto* layout = new QVBoxLayout(panel);
    QString inputHash = QStringLiteral("未提供");
    const auto inputPath = qEnvironmentVariable("CHIPCAE_NATIVE_INPUT");
    if (!inputPath.isEmpty()) {
        QFile input(inputPath);
        if (input.open(QIODevice::ReadOnly))
            inputHash = QString::fromLatin1(
                QCryptographicHash::hash(input.readAll(), QCryptographicHash::Sha256).toHex());
        else
            inputHash = QStringLiteral("输入无法读取");
    }
    auto* metadata = new QLabel(
        QStringLiteral("原生温场 · ") + qEnvironmentVariable("CHIPCAE_NATIVE_LABEL", "未标注") +
            "\n" + QStringLiteral("读取器头：") + QStringLiteral(CHIPCAE_READER_HEAD) +
            QStringLiteral("\n生产者头（证据声明）：") +
            qEnvironmentVariable("CHIPCAE_PRODUCER_HEAD", "未标注") +
            QStringLiteral("\nfield sha256：") + session->sha + QStringLiteral("\ninput sha256：") +
            inputHash,
        panel);
    metadata->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(metadata);
    auto* point = new QLineEdit(panel);
    point->setObjectName("nativePoint");
    point->setPlaceholderText("x y z（物理坐标）");
    layout->addWidget(point);
    auto* query = new QPushButton(QStringLiteral("坐标查询"), panel);
    layout->addWidget(query);
    auto* output = new QPlainTextEdit(panel);
    output->setObjectName("nativeReadings");
    output->setReadOnly(true);
    output->appendPlainText(QStringLiteral("峰值：") + session->peakReading());
    layout->addWidget(output);
    QObject::connect(query, &QPushButton::clicked, panel, [session, point, output, panel] {
        auto tokens = point->text().simplified().split(' ');
        std::array<double, 3> xyz{};
        bool valid = tokens.size() == 3;
        for (int d = 0; valid && d < 3; ++d) {
            bool ok = false;
            xyz[d] = tokens[d].toDouble(&ok);
            valid = valid && ok;
        }
        const auto cell = valid ? session->field.locate(xyz) : std::nullopt;
        panel->setProperty("probePresent", cell.has_value());
        if (cell) {
            panel->setProperty("probeCell", qulonglong(*cell));
            panel->setProperty("probeKelvin", session->field.temperatures[*cell]);
        }
        output->appendPlainText(
            point->text() + " → " +
            (valid ? session->reading(xyz) : QStringLiteral("缺失：坐标格式错误")));
    });
    return panel;
}
} // namespace chipcae::desktop
