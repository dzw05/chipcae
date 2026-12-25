#include "CompareView.hpp"
#include "readback.hpp"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QLabel>
#include <bit>
#include <cstdint>
#include <iostream>
#include <stdexcept>
using namespace chipcae::desktop::screen_compare_v1;
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("assertion failed");
}
struct Port : CompareViewPort {
    void locate(const QJsonObject&) override { throw std::runtime_error("unexpected locate"); }
};
void bits(QJsonValue value, double expected) {
    require(value.isDouble());
    require(std::bit_cast<std::uint64_t>(value.toDouble()) ==
            std::bit_cast<std::uint64_t>(expected));
}
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    try {
        QJsonObject geometry{{"layers", QJsonArray{"synthetic-display-only"}},
                             {"materials", QJsonArray{"silicon"}},
                             {"dies",
                              QJsonArray{QJsonObject{{"die_id", "D1"},
                                                     {"block_id", 0},
                                                     {"layer", "synthetic-display-only"},
                                                     {"material", "silicon"},
                                                     {"volume", 0},
                                                     {"power", 1}}}}};
        for (auto name : {"comparison.json"}) {
            QFile file(QString(FIXTURES) + "/" + name);
            require(file.open(QIODevice::ReadOnly));
            auto raw = file.readAll().toStdString();
            auto model = spike::readback(raw, "V01", "V02", geometry);
            Port left, right;
            CompareView view(left, right);
            require(view.setModel(model).accepted);
            auto snapshot = view.snapshot();
            require(snapshot["left"].toObject()["version"] == "V01");
            require(snapshot["right"].toObject()["version"] == "V02");
            auto die = snapshot["comparisonEvidence"].toObject()["dies"].toArray()[0].toObject();
            bits(die["old_point"].toObject()["delta_K"], -2.0);
            bits(die["right_peak_C"], 62.0);
            auto xyz = die["right_peak_xyz_um"].toArray();
            bits(xyz[0], 13.0);
            bits(xyz[1], 18.0);
            bits(xyz[2], 35.0);
            require(view.findChild<QLabel*>("oldPoint")->text() == "60 C -> 58 C; delta -2 K");
            require(view.findChild<QLabel*>("newPeak")->text() == "62 C at [13,18,35] um");
            auto reject = [&](std::string bytes, QString version) {
                bool rejected = false;
                try {
                    (void)spike::readback(bytes, version, "V02", geometry);
                } catch (const std::exception&) {
                    rejected = true;
                }
                require(rejected);
            };
            QFile preimage(QString(FIXTURES) + "/comparison.canonical");
            require(preimage.open(QIODevice::ReadOnly));
            reject(preimage.readAll().toStdString(), "V01");
            reject(raw, "V99");
            auto missing = raw;
            auto at = missing.find("\"schema\"");
            missing.replace(at, 8, "\"absent\"");
            reject(missing, "V01");
            auto duplicate = raw;
            duplicate.insert(duplicate.find('{') + 1, "\"schema\":\"comparison/1\",");
            reject(duplicate, "V01");
        }
        std::cout << "1 fixture readback + 4 rejection checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
