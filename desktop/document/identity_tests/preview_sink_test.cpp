// Field mapping between the frozen editor ports and the screen ledger protocol.
// Ledger rules mirrored here (jobmgr/screen_ledger/ledger.cpp @ed548f16):
//  - preview reply carries the snapshot as "preview_snapshot" (:557);
//  - submit context = command minus {op, request_id, case, preview_sha256} and must equal
//    the sealed preview context (:610-616); request key = (project_id, request_id) (:45-50).
// Synthetic test values only; no production identity or business source.
#include "../PreviewSinkV1.hpp"

#include <QJsonArray>
#include <QString>
#include <iostream>

using namespace chipcae::desktop;
namespace sink = chipcae::desktop::preview_sink_v1;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << what << '\n';
    }
}
QJsonObject ledgerContext(QJsonObject command) {
    for (const auto* k : {"op", "request_id", "case", "preview_sha256"})
        command.remove(k);
    return command;
}
QJsonObject identity() {
    return QJsonObject{{"project_id", "p-test"},
                       {"task_id", "t-test"},
                       {"design_id", "d-test"},
                       {"design_parent_id", QJsonValue::Null},
                       {"source_hash", QString(64, 'b')}};
}
QJsonObject testCase() {
    return QJsonObject{{"schema", "chipcae.screen-case/1"}, {"dies", QJsonArray{1}}};
}
QJsonObject snapshot() {
    return QJsonObject{{"planned_cells", 8}, {"selection", QJsonObject{{"k", 1}}}};
}

void preview() {
    const QJsonObject request{{"request_id", "r-preview"}, {"generation", 3}, {"case", testCase()}};
    const auto command = sink::previewCommand(request, identity());
    check(command.value("op") == "preview", "preview op");
    check(command.value("request_id") == "r-preview", "preview request_id");
    check(command.value("case") == testCase(), "preview case");
    check(command.value("project_id") == "p-test" && command.value("task_id") == "t-test",
          "preview project_id/task_id from sealed context");
    check(!command.contains("generation"), "editor generation stays out of ledger context");
    check(ledgerContext(command) == identity(), "preview context equals sealed identity");
}
void reply() {
    const QJsonObject request{{"request_id", "r-preview"}, {"generation", 3}, {"case", testCase()}};
    const QJsonObject ledger{{"status", "previewed"},
                             {"preview_snapshot", snapshot()},
                             {"preview_sha256", QString(64, 'c')}};
    const auto event = sink::previewReply(ledger, request);
    check(event.value("action") == "preview_reply", "reply action");
    check(event.value("request_id") == "r-preview", "reply request_id");
    check(event.value("generation").toInt() == 3, "reply generation");
    check(event.value("snapshot") == snapshot(), "preview_snapshot mapped to snapshot");
    check(event.value("preview_sha256") == QString(64, 'c'), "reply preview_sha256");
    check(!event.contains("preview_snapshot"), "no ledger-only key in editor event");
    // A reply using the editor key or missing the digest is not a ledger preview reply.
    check(sink::previewReply(QJsonObject{{"snapshot", snapshot()},
                                         {"preview_sha256", QString(64, 'c')}},
                             request)
              .isEmpty(),
          "reply without preview_snapshot rejected");
    check(sink::previewReply(QJsonObject{{"preview_snapshot", snapshot()}}, request).isEmpty(),
          "reply without preview_sha256 rejected");
    check(sink::previewReply(ledger, QJsonObject{{"generation", 3}}).isEmpty(),
          "reply without request_id rejected");
}
void submit() {
    const QJsonObject request{{"request_id", "r-submit"},
                              {"snapshot", snapshot()},
                              {"preview_sha256", QString(64, 'c')},
                              {"case", testCase()}};
    const auto command = sink::submitCommand(request, identity());
    check(command.value("op") == "submit", "submit op");
    check(command.value("request_id") == "r-submit", "submit request_id");
    check(command.value("preview_sha256") == QString(64, 'c'), "submit preview_sha256");
    check(command.value("case") == testCase(), "submit case");
    check(!command.contains("snapshot"), "editor snapshot key not sent to ledger");
    check(command.value("project_id") == "p-test" && command.value("task_id") == "t-test",
          "submit project_id/task_id from sealed context");
    const QJsonObject previewRequest{
        {"request_id", "r-preview"}, {"generation", 3}, {"case", testCase()}};
    check(ledgerContext(command) == ledgerContext(sink::previewCommand(previewRequest, identity())),
          "submit context equals preview context");
}
void failClosed() {
    const QJsonObject request{{"request_id", "r"}, {"generation", 1}, {"case", testCase()}};
    auto noProject = identity();
    noProject.remove("project_id");
    auto noTask = identity();
    noTask.remove("task_id");
    check(sink::previewCommand(request, noProject).isEmpty(), "preview needs project_id");
    check(sink::previewCommand(request, noTask).isEmpty(), "preview needs task_id");
    const QJsonObject submit{{"request_id", "r2"},
                             {"snapshot", snapshot()},
                             {"preview_sha256", QString(64, 'c')},
                             {"case", testCase()}};
    check(sink::submitCommand(submit, noProject).isEmpty(), "submit needs project_id");
    check(sink::submitCommand(submit, noTask).isEmpty(), "submit needs task_id");
    auto noDigest = submit;
    noDigest.remove("preview_sha256");
    check(sink::submitCommand(noDigest, identity()).isEmpty(), "submit needs preview_sha256");
    auto noCase = request;
    noCase.remove("case");
    check(sink::previewCommand(noCase, identity()).isEmpty(), "preview needs case");
    // Request fields never override the sealed context.
    auto spoof = submit;
    spoof["project_id"] = "p-other";
    spoof["task_id"] = "t-other";
    const auto command = sink::submitCommand(spoof, identity());
    check(command.value("project_id") == "p-test" && command.value("task_id") == "t-test",
          "request cannot override sealed project_id/task_id");
    // The sealed context must not carry protocol keys of its own.
    auto withOp = identity();
    withOp["op"] = "cancel";
    check(sink::previewCommand(request, withOp).isEmpty(), "context with protocol key rejected");
}
} // namespace

int main(int argc, char** argv) {
    const QString mode = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("all");
    if (mode == "all" || mode == "preview")
        preview();
    if (mode == "all" || mode == "reply")
        reply();
    if (mode == "all" || mode == "submit")
        submit();
    if (mode == "all" || mode == "failclosed")
        failClosed();
    std::cout << "preview_sink " << mode.toStdString() << " failures=" << failures << '\n';
    return failures == 0 ? 0 : 8;
}
