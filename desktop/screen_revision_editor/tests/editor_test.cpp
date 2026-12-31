#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QPushButton>
#include <bit>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <screen_revision_editor/editor_v1.hpp>
#include <stdexcept>
#include <sys/resource.h>

using chipcae::desktop::editor_v1::RevisionEditorWidget;
namespace {
QJsonObject read(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("missing fixture: " + path.toStdString());
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject() || doc.object().isEmpty())
        throw std::runtime_error("invalid/empty fixture: " + path.toStdString());
    return doc.object();
}
// Recursive comparison includes full rows and double bit patterns, no epsilon.
bool exact(const QJsonValue& actual, const QJsonValue& expected) {
    if (actual.type() != expected.type())
        return false;
    if (expected.isDouble())
        return std::bit_cast<std::uint64_t>(actual.toDouble()) ==
               std::bit_cast<std::uint64_t>(expected.toDouble());
    if (expected.isArray()) {
        auto a = actual.toArray(), e = expected.toArray();
        if (a.size() != e.size())
            return false;
        for (qsizetype i = 0; i < e.size(); ++i)
            if (!exact(a[i], e[i]))
                return false;
        return true;
    }
    if (expected.isObject()) {
        auto a = actual.toObject(), e = expected.toObject();
        if (a.keys() != e.keys())
            return false;
        for (auto it = e.begin(); it != e.end(); ++it)
            if (!exact(a.value(it.key()), it.value()))
                return false;
        return true;
    }
    return actual == expected;
}
} // namespace
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (argc != 3)
        return 2;
    const auto start = std::chrono::steady_clock::now();
    int assertions = 0, failures = 0, cases = 0;
    QJsonArray evidence;
    auto check = [&](bool pass, const QString& name) {
        ++assertions;
        if (!pass) {
            ++failures;
            std::cerr << "FAIL " << name.toStdString() << '\n';
        }
    };
    try {
        for (const QString stem :
             {"editor-power-scale", "editor-reject-and-fail", "editor-limit-reevaluate"}) {
            const auto input = read(QString(argv[1]) + "/" + stem + ".json");
            const auto expected = read(QString(argv[1]) + "/" + stem + ".expected.json");
            const auto initial = input["initial"].toObject();
            const auto scenarios = input["scenarios"].toArray();
            check(!scenarios.isEmpty(), stem + "/nonempty");
            check(scenarios.size() == expected.size(), stem + "/all branches have oracle");
            for (const auto scenario : scenarios) {
                ++cases;
                const auto spec = scenario.toObject();
                const auto name = spec["name"].toString();
                const auto before = failures;
                const auto assertions_before = assertions;
                RevisionEditorWidget widget(initial);
                for (const auto event : spec["events"].toArray()) {
                    widget.dispatch(event.toObject());
                    QApplication::processEvents();
                }
                // UI actions must reach the editor through the actual button connection.
                // The command property is an internal test seam, not screen/1 JSON.
                RevisionEditorWidget controls(initial);
                for (const QString control : {"preview", "confirm", "submit", "trial_limit"}) {
                    auto* button = controls.findChild<QPushButton*>(control);
                    check(button != nullptr, name + "/widget/" + control);
                    if (button != nullptr) {
                        button->setProperty("event_v1", QJsonObject{{"action", control}});
                        button->click();
                        QApplication::processEvents();
                        check(!controls.observe()["last_user_action"].isUndefined() &&
                                  controls.observe()["last_user_action"].toString() == control,
                              name + "/widget connected/" + control);
                    }
                }
                const auto actual = widget.observe();
                const auto want = expected[name].toObject();
                check(!want.isEmpty(), name + "/oracle exists");
                for (auto it = want.begin(); it != want.end(); ++it)
                    check(exact(actual.value(it.key()), it.value()), name + "/" + it.key());
                check(exact(actual["original_case"], initial["original_case"]),
                      name + "/immutable original");
                if (stem == "editor-limit-reevaluate" || name == "move_outside") {
                    for (const QString key : {"current_version",
                                              "published_index",
                                              "active_field",
                                              "selection",
                                              "result_id",
                                              "physics_hash",
                                              "numerical_summary",
                                              "native_calls"})
                        check(exact(actual[key], initial[key]), name + "/unchanged/" + key);
                }
                if (want.contains("ok") && !want["ok"].toBool())
                    check(!actual["errors"].toArray().isEmpty(), name + "/nonempty errors");
                if (name == "clear")
                    check(!actual["case"].toObject()["dies"].toArray().isEmpty() &&
                              actual["case"]
                                  .toObject()["dies"]
                                  .toArray()
                                  .at(0)
                                  .toObject()["spots"]
                                  .toArray()
                                  .isEmpty(),
                          name + "/cleared active spots");
                evidence.append(
                    QJsonObject{{"name", name},
                                {"category", stem == "editor-power-scale" ? "numerical" : "tierA"},
                                {"failures", failures - before},
                                {"assertions", assertions - assertions_before},
                                {"executed", true}});
            }
        }
    } catch (const std::exception& e) {
        check(false, QString::fromUtf8(e.what()));
    }
    // Explicit ports exercise integrity without the fixture translator replacing hashes.
    {
        ++cases;
        const auto before = failures;
        const auto assertions_before = assertions;
        const auto initial =
            read(QString(argv[1]) + "/editor-reject-and-fail.json")["initial"].toObject();
        auto bound = initial;
        bound["checker_lock_sha256"] =
            "a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769";
        QJsonObject request, submitted;
        chipcae::desktop::editor_v1::PortsV1 ports;
        ports.canonical_preview = [](const QJsonObject& snapshot) {
            return QJsonDocument(QJsonArray{"preview", "screen-c14n/1", snapshot})
                .toJson(QJsonDocument::Compact);
        };
        ports.preview = [&](const QJsonObject& value) { request = value; };
        ports.submit = [&](const QJsonObject& value) { submitted = value; };
        RevisionEditorWidget widget(bound, ports);
        widget.dispatch({{"action", "preview"}, {"request_id", "sealed-preview"}});
        check(!request.isEmpty(), "sealed-preview/dispatched");
        auto reply = [&](const QString& version) {
            QJsonObject snapshot{{"design_id", version}};
            return QJsonObject{
                {"action", "preview_reply"},
                {"request_id", "sealed-preview"},
                {"generation", request["generation"]},
                {"snapshot", snapshot},
                {"preview_sha256",
                 QString::fromLatin1(QCryptographicHash::hash(ports.canonical_preview(snapshot),
                                                              QCryptographicHash::Sha256)
                                         .toHex())}};
        };
        auto corrupted = reply("new-version");
        corrupted["preview_sha256"] = "invalid";
        widget.dispatch(corrupted);
        widget.dispatch({{"action", "confirm"}});
        check(!widget.observe()["confirmed"].toBool(), "sealed-preview/corruption rejected");
        const auto verified = reply("new-version");
        widget.dispatch(verified);
        widget.dispatch({{"action", "confirm"}});
        check(widget.observe()["confirmed"].toBool(), "sealed-preview/confirmed");
        widget.dispatch(reply("replacement-version"));
        widget.dispatch({{"action", "submit"}, {"request_id", "sealed-submit"}});
        check(exact(submitted["snapshot"], verified["snapshot"]), "sealed-preview/snapshot pinned");
        check(exact(submitted["preview_sha256"], verified["preview_sha256"]),
              "sealed-preview/digest pinned");
        widget.dispatch({{"action", "change_candidate"}});
        widget.dispatch({{"action", "accepted"},
                         {"request_id", "sealed-submit"},
                         {"generation", request["generation"].toInt() + 1},
                         {"design_id", "new-version"}});
        check(exact(widget.observe()["active_field"], initial["active_field"]),
              "sealed-preview/wrong generation ignored");
        widget.dispatch({{"action", "accepted"},
                         {"request_id", "sealed-submit"},
                         {"generation", request["generation"]},
                         {"design_id", "new-version"}});
        check(widget.observe()["current_version"] == "new-version",
              "sealed-preview/accepted after edit");
        check(widget.observe()["active_field"].isNull() &&
                  !widget.observe()["old_field_current"].toBool(),
              "sealed-preview/old field revoked");
        // A refused submission must not replace the pending Q3 association.
        for (const QString mode : {"control", "conflict", "duplicate", "empty", "null"}) {
            const auto label = "pending-submit/" + mode;
            int sends = 0;
            RevisionEditorWidget* target = nullptr;
            auto test_ports = ports;
            test_ports.submit = [&](const QJsonObject& command) {
                ++sends;
                if (command["request_id"] == "Q2")
                    target->dispatch({{"action", "accepted"},
                                      {"request_id", "Q2"},
                                      {"generation", request["generation"]},
                                      {"design_id", "V2"}});
            };
            RevisionEditorWidget pending(bound, test_ports);
            target = &pending;
            auto prepare = [&](const QString& version) {
                pending.dispatch({{"action", "change_candidate"}});
                pending.dispatch({{"action", "preview"}, {"request_id", "sealed-preview"}});
                pending.dispatch(reply(version));
                pending.dispatch({{"action", "confirm"}});
                check(pending.observe()["confirmed"].toBool(), label + "/confirmed");
            };
            prepare("V2");
            pending.dispatch({{"action", "submit"}, {"request_id", "Q2"}});
            check(pending.observe()["current_version"] == "V2", label + "/sync");
            prepare("V3");
            pending.dispatch({{"action", "submit"}, {"request_id", "Q3"}});
            const auto generation = request.value("generation");
            prepare(mode == "duplicate" ? "V2" : "V4");
            if (mode != "control") {
                QJsonValue id("Q2");
                if (mode == "empty")
                    id = "";
                if (mode == "null")
                    id = QJsonValue::Null;
                pending.dispatch({{"action", "submit"}, {"request_id", id}});
            }
            check(sends == 2, label + "/no-resend");
            check((pending.observe()["submission_error"] == "REQUEST_CONFLICT") ==
                      (mode == "conflict"),
                  label + "/conflict");
            pending.dispatch({{"action", "accepted"},
                              {"request_id", "Q3"},
                              {"generation", generation},
                              {"design_id", "V3"}});
            check(pending.observe()["current_version"] == "V3", label + "/async");
        }
        // Exercise the first request while the original field is still current.
        for (const QString mode : {"empty", "conflict", "busy", "sync", "reject"}) {
            const auto label = "first-submit/" + mode;
            int sends = 0;
            RevisionEditorWidget* target = nullptr;
            auto test_ports = ports;
            const auto ack = [](QString id, int gen, QString version) {
                return QJsonObject{{"action", "accepted"},
                                   {"request_id", id},
                                   {"generation", gen},
                                   {"design_id", version}};
            };
            const auto first = ack("A", 1, "V2");
            test_ports.submit = [&](const QJsonObject&) {
                if (++sends == 1 && mode == "sync") {
                    check(!target->observe()["confirmed"].toBool() &&
                              target->observe()["submit_calls"].toInt() == 1,
                          label + "/registered");
                    target->dispatch(first);
                    target->dispatch({{"action", "submit"}, {"request_id", "nested"}});
                }
            };
            RevisionEditorWidget w(bound, test_ports);
            target = &w;
            auto prepare = [&](const QString& version) {
                w.dispatch({{"action", "preview"}, {"request_id", "sealed-preview"}});
                w.dispatch(reply(version));
                w.dispatch({{"action", "confirm"}});
                check(w.observe()["confirmed"].toBool(), label + "/confirmed");
            };
            prepare("V2");
            w.dispatch({{"action", "submit"}, {"request_id", "A"}});
            if (mode != "sync") {
                w.dispatch(ack("A", 2, "V2"));
                w.dispatch({{"action", "change_candidate"}});
                prepare("V3");
                if (mode == "busy") {
                    w.dispatch({{"action", "submit_reply"},
                                {"request_id", "A"},
                                {"generation", 2},
                                {"status", "BUSY"}});
                    w.dispatch(
                        {{"action", "submit_reply"}, {"request_id", "A"}, {"status", "duplicate"}});
                    w.dispatch({{"action", "submit"}, {"request_id", "B"}});
                    check(w.observe()["submission_error"] == "BUSY", label + "/blocked");
                } else if (mode == "reject") {
                    w.dispatch(
                        {{"action", "submit_reply"}, {"request_id", "A"}, {"status", "BUSY"}});
                    w.dispatch(first);
                } else {
                    w.dispatch({{"action", "submit"}, {"request_id", mode == "empty" ? "" : "A"}});
                    if (mode == "conflict")
                        check(w.observe()["submission_error"] == "REQUEST_CONFLICT",
                              label + "/precedence");
                }
                check(w.observe()["active_field"] == "F1" &&
                          w.observe()["old_field_current"].toBool(),
                      label + "/before-acceptance");
                if (mode != "reject")
                    w.dispatch(first);
            }
            check(sends == 1, label + "/one-send");
            if (mode != "reject") {
                w.dispatch(first);
                w.dispatch({{"action", "failed"},
                            {"request_id", "A"},
                            {"generation", 1},
                            {"design_id", "V2"}});
                check(w.observe()["current_version"] == "V2" &&
                          w.observe()["active_field"].isNull() &&
                          !w.observe()["old_field_current"].toBool(),
                      label + "/retired");
            }
            if (mode == "busy" || mode == "reject") {
                w.dispatch({{"action", "submit"}, {"request_id", "B"}});
                w.dispatch(ack("B", 2, "V3"));
                w.dispatch(first);
                check(sends == 2 && w.observe()["current_version"] == "V3" &&
                          w.observe()["active_field"].isNull(),
                      label + "/next-no-rollback");
            }
        }
        evidence.append(QJsonObject{{"name", "sealed-preview"},
                                    {"category", "tierA"},
                                    {"executed", true},
                                    {"failures", failures - before},
                                    {"assertions", assertions - assertions_before}});
    }
    check(cases >= 41 && assertions > cases, "coverage/nonempty aggregate");
    struct rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
#if defined(__APPLE__)
    const double peak_rss_bytes = static_cast<double>(usage.ru_maxrss);
#else
    const double peak_rss_bytes = static_cast<double>(usage.ru_maxrss) * 1024.0;
#endif
    const auto elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    QJsonObject report{
        {"cases", cases},
        {"assertions", assertions},
        {"failures", failures},
        {"wall_seconds", elapsed},
        {"peak_rss_bytes", peak_rss_bytes},
        {"exchange_bytes", QJsonValue::Null},
        {"exchange_measurement", "UNVERIFIED: no product transport linked"},
        {"subcases", evidence},
        {"missing_evidence",
         QJsonArray{QJsonObject{{"status", "UNVERIFIED"},
                                {"source", "I25@3.2 checker-lock; N1; desktop-bind; N4"},
                                {"owner", "Zhiwei"},
                                {"reason",
                                 "signed checker and product integration "
                                 "unavailable; synthetic binding only"}}}}};
    QFile output(argv[2]);
    if (!output.open(QIODevice::WriteOnly) || output.write(QJsonDocument(report).toJson()) < 0)
        return 2;
    std::cerr << "cases=" << cases << " assertions=" << assertions << " failures=" << failures
              << '\n';
    return failures == 0 ? 0 : 1;
}
