#include "ResultSession.hpp"
#include "ResultView.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QVTKOpenGLNativeWidget.h>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkDataSet.h>
using namespace chipcae::desktop;
namespace {
void need(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
}
void save(const QString& path, const QJsonObject& object) {
    QFile file(path);
    need(file.open(QIODevice::WriteOnly | QIODevice::NewOnly), "output exists or cannot create");
    const auto data = QJsonDocument(object).toJson();
    need(file.write(data) == data.size(), "write failed");
}
QJsonObject fixture() {
    return QJsonDocument::fromJson(
               R"({"axes":{"x":[0,1,2],"y":[0,1],"z":[0,1]},"axis_order":["x","y","z"],"coordinate_unit":"m","cv_id_formula":"(i*ny+j)*nz+k","temperature_K":[[[300]],[[310]]],"material_ids":[[[0]],[[0]]],"materials_W_mK":[[1,1,1]],"cv_id":[[[0]],[[1]]],"receipt":{"temperature_K":310,"index_xyz":[1,0,0],"cv_id":1,"xyz_m":[1.5,0.5,0.5]}})")
        .object();
}
void selfTest() {
    QTemporaryDir tmp;
    const auto path = tmp.filePath("thermal.json");
    auto good = fixture();
    save(path, good);
    ResultSession session;
    need(session.open(path), "valid structured thermal result rejected");
    auto object = session.loadStep(0, "T");
    auto* grid = vtkDataSet::SafeDownCast(object);
    need(grid && grid->GetNumberOfCells() == 2, "cell inventory changed");
    need(std::abs(grid->GetCellData()->GetArray("T")->GetComponent(1, 0) - 310) < 1e-12,
         "cell temperature changed");
    need(!session.loadStep(0, "absent"), "unknown thermal field accepted");
    need(!session.loadStep(1), "unknown thermal step accepted");
    ResultView view;
    need(view.loadStep(session, 0), "desktop view refused thermal result");
    need(view.colorRange().valid && std::abs(view.colorRange().max - 310) < 1e-12,
         "desktop cell temperature range wrong");
    need(view.tmaxText().contains("310"), "desktop hotspot summary absent");
    int count = 0;
    const auto reject = [&](QJsonObject bad) {
        const auto p = tmp.filePath(QString("bad-%1.json").arg(count++));
        save(p, bad);
        ResultSession reader;
        need(!reader.open(p), "malformed thermal result accepted");
    };
    auto bad = good;
    bad["coordinate_unit"] = "mm";
    reject(bad);
    bad = good;
    auto axes = bad["axes"].toObject();
    axes["x"] = QJsonArray{0, 0, 2};
    bad["axes"] = axes;
    reject(bad);
    bad = good;
    bad["cv_id"] = QJsonArray{QJsonArray{QJsonArray{0}}, QJsonArray{QJsonArray{0}}};
    reject(bad);
    bad = good;
    bad["temperature_K"] = QJsonArray{QJsonArray{QJsonArray{300}}};
    reject(bad);
    bad = good;
    bad["temperature_K"] =
        QJsonArray{QJsonArray{QJsonArray{QJsonValue::Null}}, QJsonArray{QJsonArray{310}}};
    reject(bad);
    bad = good;
    auto peak = bad["receipt"].toObject();
    peak["temperature_K"] = 309;
    bad["receipt"] = peak;
    reject(bad);
    bad = good;
    peak = bad["receipt"].toObject();
    peak["xyz_m"] = QJsonArray{1.51, 0.5, 0.5};
    bad["receipt"] = peak;
    reject(bad);
    bad = good;
    bad["material_ids"] = QJsonArray{QJsonArray{QJsonArray{0}}, QJsonArray{QJsonArray{1}}};
    reject(bad);
    QFile changed(path);
    need(changed.open(QIODevice::Append), "cannot mutate test result");
    changed.write(" ");
    changed.close();
    need(!session.loadStep(0), "changed thermal source accepted after open");
    std::cout << "desktop structured thermal positive and " << count + 1
              << " negative controls PASS\n";
}
} // namespace
int main(int argc, char** argv) try {
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    if (argc == 2 && QString(argv[1]) == "--self-test") {
        selfTest();
        return 0;
    }
    need(argc == 4 || argc == 5,
         "usage: chipcae-thermal-readback thermal.json expected_sha256 receipt.json [capture.png]");
    ResultSession session;
    need(session.open(QString::fromLocal8Bit(argv[1])), "desktop open failed");
    const auto manifest = session.manifest();
    const auto sha = manifest["thermal_source_sha256"].toString();
    need(sha == QString::fromLatin1(argv[2]), "result SHA differs from accepted thermal result");
    ResultView view;
    need(view.loadStep(session, 0), "desktop loadStep failed");
    const auto range = view.colorRange();
    need(range.valid && range.unit == "K", "desktop thermal color range missing");
    const auto peak = manifest["summary"].toArray().at(0).toObject();
    need(std::abs(range.max - peak["value"].toDouble()) <= 1e-10, "desktop hotspot differs");
    auto* grid = view.displayed("hex");
    need(grid && grid->GetNumberOfCells() > 0, "desktop field empty");
    QJsonObject receipt{{"desktop_readback", true},
                        {"result_sha256", sha},
                        {"desktop_result_sha256", sha},
                        {"cells", grid->GetNumberOfCells()},
                        {"hotspot_temperature_k", range.max},
                        {"hotspot_xyz_m", peak["xyz"]},
                        {"desktop_summary", view.tmaxText()},
                        {"reader", "ResultSession/ResultView"}};
    QFile source(QString::fromLocal8Bit(argv[1]));
    need(source.open(QIODevice::ReadOnly), "cannot reopen thermal audit");
    const auto raw = source.readAll();
    need(QString::fromLatin1(QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex()) ==
             sha,
         "thermal audit changed during desktop readback");
    const auto audit = QJsonDocument::fromJson(raw).object();
    for (const auto* key : {"input_W",
                            "external_W",
                            "true_relative_residual",
                            "mapping_sha256",
                            "assembly_sha256",
                            "qualification"})
        receipt[key] = audit[key];
    receipt["lid_top_heat_flow_w"] = audit["side_outward_W"].toObject()["zmax"];
    if (argc == 5) {
        need(view.capture(QString::fromLocal8Bit(argv[4])), "desktop capture failed");
        QImage image(QString::fromLocal8Bit(argv[4]));
        need(!image.isNull(), "desktop capture unreadable");
        qsizetype changed = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                changed += image.pixel(x, y) != image.pixel(0, 0);
        need(changed > 100, "desktop capture blank");
        QFile capture(QString::fromLocal8Bit(argv[4]));
        need(capture.open(QIODevice::ReadOnly), "cannot hash desktop capture");
        receipt["capture_sha256"] = QString::fromLatin1(
            QCryptographicHash::hash(capture.readAll(), QCryptographicHash::Sha256).toHex());
        receipt["capture_pixels_changed"] = qint64(changed);
    }
    save(QString::fromLocal8Bit(argv[3]), receipt);
    std::cout << QJsonDocument(receipt).toJson(QJsonDocument::Compact).constData() << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
