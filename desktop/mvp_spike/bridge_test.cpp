#include "../../io/screen_compare/internal/types.hpp"
#include "CompareView.hpp"
#include "readback.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <iostream>
#include <stdexcept>
using namespace chipcae::desktop::screen_compare_v1;
using namespace chipcae::screen_compare::internal;
namespace {
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
std::string load(const QString& path) {
    QFile f(path);
    require(f.open(QIODevice::ReadOnly), "cannot open input");
    return f.readAll().toStdString();
}
QJsonObject geometry(bool multi) {
    QJsonArray dies;
    int block = 0;
    for (const auto& id : multi ? QStringList{"A", "B"} : QStringList{"D1"})
        dies.append(QJsonObject{{"die_id", id},
                                {"block_id", block++},
                                {"layer", "display"},
                                {"material", "silicon"},
                                {"volume", 0},
                                {"power", 0}});
    return {{"dies", dies},
            {"layers", QJsonArray{"display"}},
            {"materials", QJsonArray{"silicon"}},
            {"oldPoint", "STALE CACHE"},
            {"newPeak", "STALE CACHE"},
            {"readbackDies", QJsonArray{"STALE CACHE"}}};
}
struct Port : CompareViewPort {
    void locate(const QJsonObject&) override { throw std::runtime_error("unexpected locate"); }
};
void rejected(const std::string& raw, const QJsonObject& g, bool multi, const QString& left = {}) {
    bool caught = false;
    try {
        (void)spike::readback(raw,
                              left.isEmpty() ? (multi ? "diagnostic-A" : "V01") : left,
                              multi ? "diagnostic-B" : "V02",
                              g);
    } catch (const std::exception& e) {
        caught = true;
        std::cout << "REJECTED: " << e.what() << '\n';
    }
    require(caught, "expected rejection");
}
void positive(const std::string& raw, bool multi) {
    auto model = spike::readback(
        raw, multi ? "diagnostic-A" : "V01", multi ? "diagnostic-B" : "V02", geometry(multi));
    auto original = QJsonDocument::fromJson(QByteArray::fromStdString(raw)).object();
    require(model["comparisonEvidence"].toObject() == original, "evidence changed");
    auto rows = model["readbackDies"].toArray();
    require(rows.size() == (multi ? 2 : 1), "missing per-die readback");
    for (qsizetype i = 0; i < rows.size(); ++i) {
        auto row = rows[i].toObject();
        auto die = original["dies"].toArray()[i].toObject();
        require(row["die_id"] == die["die_id"], "wrong die association");
        require(row["old_point"] == die["old_point"], "old point changed");
        require(row["right_peak_C"] == die["right_peak_C"], "peak changed");
        require(row["right_peak_xyz_um"] == die["right_peak_xyz_um"], "peak location changed");
        if (multi) {
            require(row["old_point"].toObject()["right_C"].isNull(), "missing point filled");
            require(row["old_point"].toObject()["delta_K"].isNull(), "missing delta filled");
            auto text = row["oldPoint"].toString();
            require(text.contains("null") && text.contains("POINT_MISSING") &&
                        text.contains("complete stored probe key unavailable or invalidated"),
                    "missing point attribution not displayed");
        }
    }
    Port left, right;
    CompareView view(left, right);
    require(view.setModel(model).accepted, "view rejected readback");
    auto text = view.findChild<QLabel*>("oldPoint")->text();
    require(!text.contains("STALE CACHE"), "cached reading used");
    if (multi) {
        require(text.contains("A: ") && text.contains("B: ") && text.contains("null") &&
                    text.contains("POINT_MISSING"),
                "per-die null labels missing");
        require(view.findChild<QLabel*>("newPeak")->text().contains("B: "),
                "peak die label missing");
    } else {
        require(text == "60 C -> 58 C; delta -2 K", "single die display changed");
    }
    require(view.snapshot()["solve_calls"].toInt(-1) == 0, "unexpected solve");
    std::cout << QJsonDocument(model).toJson().toStdString();
}
} // namespace
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    try {
        require(argc >= 3, "mode and comparison path required");
        const QString mode = argv[1];
        const bool multi = mode.startsWith("double");
        const auto raw = load(argv[2]);
        if (multi) {
            require(argc >= 4, "sealed field directory required");
            const QStringList expected{
                "6b3a5933c9bb67127e67a7d21c565dfb4d9d50fc3ab4f5c2552f9acf1f922d5e",
                "1e618da52192f9a19ca4c982ca206f65e61091ec3175185b9a5052f8ee312ab5"};
            int i = 0;
            for (const auto& name : {"A.field", "B.field"}) {
                auto bytes = load(QString(argv[3]) + "/" + name);
                auto hash = QCryptographicHash::hash(QByteArray::fromStdString(bytes),
                                                     QCryptographicHash::Sha256)
                                .toHex();
                require(QString::fromLatin1(hash) == expected[i++], "sealed field changed");
                std::cout << name << " bytes=" << bytes.size() << " sha256=" << hash.constData()
                          << '\n';
            }
        }
        if (mode == "double-reversed" || mode == "double-missing") {
            // 诊断，非真实未知输入验收。Only offline envelope copies are mutated.
            require(argc == 5, "diagnostic run directory required");
            auto altered = read_comparison(raw);
            if (mode == "double-reversed") {
                auto first = altered["dies"][0];
                altered["dies"][0] = altered["dies"][1];
                altered["dies"][1] = first;
            } else {
                altered["dies"].erase(altered["dies"].array_range().begin() + 1);
            }
            const auto path = QString(argv[4]) + "/" + mode + ".comparison.json";
            QFile copy(path);
            require(copy.open(QIODevice::WriteOnly), "cannot write diagnostic copy");
            const auto encoded = write_comparison(altered);
            require(copy.write(QByteArray::fromStdString(encoded)) ==
                        static_cast<qint64>(encoded.size()),
                    "copy write failed");
            copy.close();
            const auto variant = load(path);
            if (mode == "double-missing") {
                rejected(variant, geometry(true), true);
            } else {
                // 诊断，非真实未知输入验收。Ruling:
                // /workspace/handoff/rulings/desktop-ab-reverse-order-1225-2115.md
                QJsonObject returned;
                bool succeeded = false;
                bool caught = false;
                try {
                    returned =
                        spike::readback(variant, "diagnostic-A", "diagnostic-B", geometry(true));
                    succeeded = true;
                } catch (const Diagnostic& e) {
                    require(e.code == "INPUT_INVALID", "wrong rejection code");
                    require(std::string(e.what()) == "die union must be UTF-8 sorted",
                            "wrong codec rejection reason");
                    require(e.pointer == "/dies/1/die_id", "wrong codec rejection location");
                    caught = true;
                    std::cout << "REJECTED: " << e.code << ": " << e.what() << '\n';
                }
                require(!succeeded, "reversed envelope unexpectedly returned readback");
                require(caught, "expected sorted-die codec rejection");
                require(returned.isEmpty() && !returned.contains("readbackDies") &&
                            !returned.contains("oldPoint") && !returned.contains("newPeak"),
                        "rejected envelope returned readback values");
            }
        } else if (mode.endsWith("positive")) {
            positive(raw, multi);
        } else {
            auto g = geometry(multi);
            rejected(raw, g, multi, "WRONG-DESIGN");
            auto dies = g["dies"].toArray();
            auto wrong = dies[0].toObject();
            wrong["die_id"] = "UNKNOWN";
            dies[0] = wrong;
            g["dies"] = dies;
            rejected(raw, g, multi);
            if (multi) {
                g = geometry(true);
                dies = g["dies"].toArray();
                dies[1] = dies[0];
                g["dies"] = dies;
                rejected(raw, g, true);
                g = geometry(true);
                dies = g["dies"].toArray();
                dies.removeLast();
                g["dies"] = dies;
                rejected(raw, g, true);
            }
            for (const auto& key : {"source_result_id", "die_id"}) {
                auto altered = read_comparison(raw);
                altered["dies"][0]["old_point"]["key"][key] = "WRONG";
                // Re-sign the test mutation so identity validation, rather than digest failure,
                // must reject it. Production readback still uses the strict codec.
                rejected(write_comparison(altered), geometry(multi), multi);
            }
            if (multi) {
                auto reversed = geometry(true);
                auto rows = reversed["dies"].toArray();
                QJsonValue first = rows[0];
                rows[0] = rows[1];
                rows[1] = first;
                reversed["dies"] = rows;
                auto model = spike::readback(raw, "diagnostic-A", "diagnostic-B", reversed);
                require(model["readbackDies"].toArray()[0].toObject()["die_id"] == "A",
                        "binding depends on array position");
            }
        }
        std::cout << mode.toStdString() << " PASS\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
