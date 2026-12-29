// S4b neighbor-die: the 8 counterexamples of the architect-signed definition (§3),
// the applicability states (§2) and the frozen neighbor_basis interface (§4).
#include "CompareView.hpp"
#include "NeighborDie.hpp"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QSurfaceFormat>
#include <QTableWidget>
#include <QVTKOpenGLNativeWidget.h>
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace chipcae::desktop::screen_compare_v1;
namespace {
int checks = 0, failures = 0;
void check(bool ok, const std::string& message) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << message << '\n';
    }
}
AssemblyBody
box(std::string id, std::string type, std::array<double, 3> lo, std::array<double, 3> hi) {
    return {std::move(id), std::move(type), lo, hi};
}
// Counterexample 1: centroid distance would pick the wrong die.
void centroid() {
    // Large die L touches the home die H on its +x face (gap 0) but its centroid is far;
    // small die S sits 1 mm away with a much nearer centroid.
    std::vector<AssemblyBody> b{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("L", "die", {1e-3, -20e-3, 0}, {41e-3, 21e-3, 1e-4}),
        box("S", "die", {-2e-3, 0, 0}, {-1e-3, 1e-3, 1e-4}),
    };
    auto r = selectNeighborDie(b, "H");
    check(r.status == "ok" && r.neighbor == "L" && r.gapM == 0.0,
          "CE1 edge-touching die beats nearer centroid");
}
// Counterexample 2: no mesh adjacency; underfill between dies still counts as a gap.
void meshAdjacency() {
    std::vector<AssemblyBody> b{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("UF", "underfill", {1e-3, 0, 0}, {1.00002e-3, 1e-3, 1e-4}),
        box("N", "die", {1.00002e-3, 0, 0}, {2e-3, 1e-3, 1e-4}),
    };
    auto r = selectNeighborDie(b, "H");
    check(r.status == "ok" && r.neighbor == "N", "CE2 die behind underfill is still the neighbor");
    check(r.gapM && std::fabs(*r.gapM - 2e-8) < 1e-15, "CE2 gap from raw box bounds, not cells");
}
// Counterexample 3: the home die is never its own neighbor.
void self() {
    std::vector<AssemblyBody> b{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("F", "die", {5e-3, 0, 0}, {6e-3, 1e-3, 1e-4}),
    };
    auto r = selectNeighborDie(b, "H");
    check(r.status == "ok" && r.neighbor == "F" && r.neighbor != "H", "CE3 home die excluded");
    auto one = selectNeighborDie({b[0]}, "H");
    check(one.status == "single-die" && one.neighbor.empty(),
          "CE3 lone die yields single-die, not itself");
}
// Counterexample 4: TIM, lid, substrate and passives are not dies.
void nonDie() {
    std::vector<AssemblyBody> b{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("TIM", "tim", {0, 0, 1e-4}, {1e-3, 1e-3, 2e-4}),
        box("LID", "lid", {0, 0, 2e-4}, {1e-3, 1e-3, 3e-4}),
        box("SUB", "substrate", {0, 0, -1e-3}, {1e-3, 1e-3, 0}),
        box("CAP", "passive", {1e-3, 0, 0}, {1.1e-3, 1e-3, 1e-4}),
    };
    auto r = selectNeighborDie(b, "H");
    check(r.status == "single-die" && r.neighbor.empty(), "CE4 touching non-die bodies ignored");
    b.push_back(box("D2", "die", {9e-3, 0, 0}, {10e-3, 1e-3, 1e-4}));
    r = selectNeighborDie(b, "H");
    check(r.status == "ok" && r.neighbor == "D2",
          "CE4 far die chosen over touching non-die bodies");
}
// Counterexample 5: only B geometry; the API takes one assembly, and the view rejects other rules.
void bOnly() {
    std::vector<AssemblyBody> aPrime{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("X", "die", {1e-3, 0, 0}, {2e-3, 1e-3, 1e-4}),
    };
    std::vector<AssemblyBody> bAsm{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("X", "die", {8e-3, 0, 0}, {9e-3, 1e-3, 1e-4}),
        box("Y", "die", {3e-3, 0, 0}, {4e-3, 1e-3, 1e-4}),
    };
    check(selectNeighborDie(aPrime, "H").neighbor == "X", "CE5 A' alone would give X");
    auto r = selectNeighborDie(bAsm, "H");
    check(r.neighbor == "Y" && r.gapM == 2e-3, "CE5 B assembly decides (Y), independent of A'");
    auto stacked = selectNeighborDie({box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
                                      box("T", "die", {0, 0, 1.5e-4}, {1e-3, 1e-3, 2.5e-4}),
                                      box("Z", "die", {1.2e-3, 0, 0}, {2e-3, 1e-3, 1e-4})},
                                     "H");
    check(stacked.neighbor == "T", "CE5 stacked die counted in 3D");
}
// Counterexample 6: no thermal criterion; bodies carry no temperature and order is geometric.
void thermal() {
    // The far die F would be "closer" by thermal resistance if it were on a shared spreader;
    // selection must ignore that and stay purely geometric.
    std::vector<AssemblyBody> b{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("F", "die", {4e-3, 0, 0}, {5e-3, 1e-3, 1e-4}),
        box("G", "die", {0, 2e-3, 0}, {1e-3, 3e-3, 1e-4}),
        box("SPR", "spreader", {0, 0, 1e-4}, {5e-3, 1e-3, 5e-4}),
    };
    auto r = selectNeighborDie(b, "H");
    check(r.neighbor == "G" && r.gapM == 1e-3, "CE6 geometric gap only");
}
// Counterexample 7: no tolerance merge; exact ties break by byte order and are listed.
void tolerance() {
    const double g = 1e-3;
    std::vector<AssemblyBody> b{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("b", "die", {1e-3 + g, 0, 0}, {3e-3, 1e-3, 1e-4}),
        box("B", "die", {0, 1e-3 + g, 0}, {1e-3, 3e-3, 1e-4}),
        box("a", "die", {-1e-3 - g, 0, 0}, {-g, 1e-3, 1e-4}),
    };
    auto r = selectNeighborDie(b, "H");
    // b and B lie at the same exact gap; "B" (0x42) < "b" (0x62) by byte order.
    check(r.status == "ok" && r.neighbor == "B", "CE7 byte-order tie break");
    check(r.ties == std::vector<std::string>{"a", "b"} || r.ties == std::vector<std::string>{"b"},
          "CE7 ties listed");
    std::vector<AssemblyBody> near{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("P", "die", {std::nextafter(2e-3, 1.0), 0, 0}, {3e-3, 1e-3, 1e-4}),
        box("Q", "die", {0, 1e-3 + g, 0}, {1e-3, 3e-3, 1e-4}),
    };
    auto n = selectNeighborDie(near, "H");
    check(n.neighbor == "Q" && n.ties.empty(), "CE7 one-ulp difference is not merged into a tie");
}
// Applicability states (§2).
void states() {
    std::vector<AssemblyBody> b{
        box("H", "die", {0, 0, 0}, {1e-3, 1e-3, 1e-4}),
        box("SUB", "substrate", {0, 0, -1e-3}, {1e-3, 1e-3, 0}),
        box("N", "die", {2e-3, 0, 0}, {3e-3, 1e-3, 1e-4}),
    };
    check(selectNeighborDie(b, "SUB").status == "not-in-die", "peak in substrate -> not-in-die");
    auto u = selectNeighborDie(b, std::nullopt);
    check(u.status == "unavailable" && u.reason && !u.reason->empty(),
          "unreadable ownership -> unavailable");
    check(selectNeighborDie(b, "GHOST").status == "unavailable", "unknown body -> unavailable");
    auto unl = b;
    unl[2].type.clear();
    check(selectNeighborDie(unl, "H").status == "unavailable",
          "missing die type label -> unavailable");
    auto nog = b;
    nog[2].lo.reset();
    check(selectNeighborDie(nog, "H").status == "unavailable", "missing geometry -> unavailable");
    auto host = std::vector<AssemblyBody>{box("host_si", "die", {0, 0, 0}, {1e-2, 1e-2, 7.75e-4})};
    check(selectNeighborDie(host, "host_si").status == "single-die",
          "RB1-like host_si only -> single-die");
}
QJsonObject load(const QString& stem) {
    QFile file(QStringLiteral(FIXTURE_DIR) + "/compare-" + stem + ".json");
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("fixture open failed");
    return QJsonDocument::fromJson(file.readAll()).object();
}
struct Port : CompareViewPort {
    void locate(const QJsonObject&) override {}
};
QJsonObject basis(QString status, QJsonValue gap, QJsonArray ties, QJsonValue reason) {
    return {{"rule", kNeighborRule},
            {"gap_m", gap},
            {"ties", ties},
            {"status", status},
            {"reason", reason}};
}
bool accepts(QJsonObject m,
             QString* labelText = nullptr,
             int* rows = nullptr,
             bool* oldShown = nullptr) {
    Port l, r;
    CompareView view(l, r);
    auto res = view.setModel(m);
    if (res.accepted) {
        view.show();
        QApplication::processEvents();
        if (auto* w = view.findChild<QLabel*>("neighborBasis"); w && labelText)
            *labelText = w->text();
        if (auto* t = view.findChild<QTableWidget*>("dieTable"); t && rows)
            *rows = t->rowCount();
        if (auto* o = view.findChild<QLabel*>("oldPoint"); o && oldShown)
            *oldShown = o->isVisibleTo(&view);
    }
    return res.accepted;
}
// Counterexample 8 and the frozen interface (§4).
void view() {
    const auto base = load("moving-source");
    check(accepts(base), "existing fixture unchanged and accepted without neighbor_basis");
    auto ok = base;
    ok["neighbor_basis"] = basis("ok", 2.5e-4, QJsonArray{"DieC"}, QJsonValue::Null);
    QString text;
    int rows = 0;
    bool oldShown = false;
    check(accepts(ok, &text, &rows, &oldShown), "ok basis accepted");
    check(text == QString::fromUtf8("几何最近（间距 0.00025000000000000001 m）；并列：DieC"),
          "ok label text: " + text.toStdString());
    check(!text.contains("°C") && !text.contains(" K"), "CE8 no temperature in neighbor label");
    check(oldShown, "oldPoint row independent of neighbor status");
    auto extra = ok;
    auto nb = extra["neighbor_basis"].toObject();
    nb["temperature"] = 351.0;
    extra["neighbor_basis"] = nb;
    check(!accepts(extra), "CE8 extra field (temperature) rejected");
    auto geom = ok;
    nb = geom["neighbor_basis"].toObject();
    nb.remove("reason");
    nb["geometry"] = QJsonArray{0, 0, 0};
    geom["neighbor_basis"] = nb;
    check(!accepts(geom), "CE8 geometry payload rejected");
    auto rule = ok;
    nb = rule["neighbor_basis"].toObject();
    nb["rule"] = "min-euclid-gap/A-assembly";
    rule["neighbor_basis"] = nb;
    check(!accepts(rule), "CE5 A' rule rejected");
    nb["rule"] = "centroid";
    rule["neighbor_basis"] = nb;
    check(!accepts(rule), "CE1 centroid rule rejected");
    auto tie = ok;
    tie["neighbor_basis"] = basis("ok", 0.0, QJsonArray{"DieA"}, QJsonValue::Null);
    check(!accepts(tie), "CE7 tie smaller than chosen id rejected (byte order)");
    tie["neighbor_basis"] = basis("ok", 0.0, QJsonArray{"DieB"}, QJsonValue::Null);
    check(!accepts(tie), "CE3 chosen die listed as its own tie rejected");
    for (auto [status, want] : {std::pair{"not-in-die", "不适用：新峰不在 die 内"},
                                std::pair{"single-die", "无相邻 die"}}) {
        auto m = base;
        m["neighbor"] = "";
        m["neighbor_basis"] = basis(status, QJsonValue::Null, {}, QJsonValue::Null);
        rows = 0;
        check(accepts(m, &text, &rows, &oldShown) && text == QString::fromUtf8(want) && oldShown,
              std::string("status ") + status);
        check(rows == base["dies"].toArray().size(), std::string("no neighbor row for ") + status);
        auto bad = m;
        bad["neighbor"] = "DieB";
        check(!accepts(bad), std::string("neighbor id forbidden for ") + status);
        bad = m;
        bad["neighbor_basis"] = basis(status, 1e-3, {}, QJsonValue::Null);
        check(!accepts(bad), std::string("gap forbidden for ") + status);
    }
    auto un = base;
    un.remove("neighbor");
    un["neighbor_basis"] = basis("unavailable", QJsonValue::Null, {}, "die type label missing");
    check(accepts(un, &text) &&
              text == QString::fromUtf8("相邻 die 不可用：die type label missing"),
          "unavailable shows reason");
    un["neighbor_basis"] = basis("unavailable", QJsonValue::Null, {}, QJsonValue::Null);
    check(!accepts(un), "unavailable without reason rejected");
    auto neg = ok;
    neg["neighbor_basis"] = basis("ok", -1e-3, {}, QJsonValue::Null);
    check(!accepts(neg), "negative gap rejected");
    auto noid = ok;
    noid["neighbor"] = "";
    check(!accepts(noid), "ok without neighbor id rejected");
    auto st = ok;
    st["neighbor_basis"] = basis("nearest", 0.0, {}, QJsonValue::Null);
    check(!accepts(st), "unknown status rejected");
}
} // namespace
int main(int argc, char** argv) {
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    try {
        centroid();
        meshAdjacency();
        self();
        nonDie();
        bOnly();
        thermal();
        tolerance();
        states();
        view();
    } catch (const std::exception& e) {
        check(false, std::string("exception: ") + e.what());
    }
    std::cout << "neighbor assertions=" << checks << " failures=" << failures << '\n';
    return failures == 0 && checks > 0 ? 0 : 1;
}
