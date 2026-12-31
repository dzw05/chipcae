#include <QComboBox>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUuid>
#include <QVBoxLayout>
#include <cmath>
#include <power_rules.hpp>
#include <screen_revision_editor/editor_v1.hpp>

namespace chipcae::desktop::editor_v1 {
namespace {
const QString lock = "a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769";
QByteArray encode(const QJsonObject& o) {
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}
} // namespace
RevisionEditorWidget::RevisionEditorWidget(const QJsonObject& initial, PortsV1 ports)
    : ports_(std::move(ports)), initial_(initial), state_(initial),
      candidate_(initial["case"].toObject()),
      checker_lock_(initial["checker_lock_sha256"].toString()) {
    auto* layout = new QVBoxLayout(this);
    auto* die = new QLineEdit(this);
    die->setObjectName("die_id");
    die->setPlaceholderText("Die identifier");
    layout->addWidget(die);
    auto* power = new QLineEdit(this);
    power->setObjectName("power_W");
    power->setPlaceholderText("Power (W)");
    layout->addWidget(power);
    auto* distribution = new QComboBox(this);
    distribution->setObjectName("distribution");
    distribution->addItems({"", "scale", "clear", "uniform"});
    layout->addWidget(distribution);
    auto* set = new QPushButton("Apply power", this);
    set->setObjectName("apply_power");
    layout->addWidget(set);
    connect(set, &QPushButton::clicked, this, [this, die, power, distribution] {
        bool ok = false;
        double watts = power->text().toDouble(&ok);
        if (ok && std::isfinite(watts))
            dispatch(QJsonObject{{"action", "edit"},
                                 {"op", "set"},
                                 {"die_id", die->text()},
                                 {"power_W", watts},
                                 {"distribution", distribution->currentText()}});
    });
    auto* spot = new QLineEdit(this);
    spot->setObjectName("spot_id");
    spot->setPlaceholderText("Spot identifier");
    layout->addWidget(spot);
    auto* dx = new QLineEdit(this);
    dx->setObjectName("delta_x_um");
    auto* dy = new QLineEdit(this);
    dy->setObjectName("delta_y_um");
    layout->addWidget(dx);
    layout->addWidget(dy);
    auto* move = new QPushButton("Move spot", this);
    move->setObjectName("move_spot");
    layout->addWidget(move);
    connect(move, &QPushButton::clicked, this, [this, die, spot, dx, dy] {
        bool xok = false, yok = false;
        double x = dx->text().toDouble(&xok), y = dy->text().toDouble(&yok);
        if (xok && yok && std::isfinite(x) && std::isfinite(y))
            dispatch(QJsonObject{{"action", "edit"},
                                 {"op", "move"},
                                 {"die_id", die->text()},
                                 {"spot_id", spot->text()},
                                 {"delta_um", QJsonArray{x, y}}});
    });
    auto* assessment = new QLineEdit(this);
    assessment->setObjectName("assessment_id");
    assessment->setPlaceholderText("Assessment identifier");
    layout->addWidget(assessment);
    auto* limit = new QLineEdit(this);
    limit->setObjectName("limit_C");
    limit->setPlaceholderText("Trial temperature limit (°C)");
    layout->addWidget(limit);
    for (const QString action : {"preview", "confirm", "submit", "trial_limit"}) {
        auto* button = new QPushButton(action, this);
        button->setObjectName(action);
        layout->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, button, action, assessment, limit] {
            auto event = button->property("event_v1").toJsonObject();
            event["action"] = action;
            if (action == "trial_limit" && !event.contains("limit_C")) {
                bool ok = false;
                auto value = limit->text().toDouble(&ok);
                if (ok)
                    event["limit_C"] = value;
                event["assessment_id"] = assessment->text();
            }
            dispatch(event);
        });
    }
}
void RevisionEditorWidget::invalidate() {
    ++generation_;
    state_["confirmed"] = false;
    state_["eligible"] = false;
    preview_ = {};
    preview_request_.clear();
}
void RevisionEditorWidget::apply(const QJsonObject& edit) {
    QByteArray request = "{\"schema\":\"screen-power/1\",\"checker_lock_sha256\":\"" +
                         checker_lock_.toUtf8() +
                         "\",\"case\":" + (raw_.isEmpty() ? encode(candidate_) : raw_.toUtf8()) +
                         ",\"edit\":" + encode(edit) + "}";
    auto result =
        QJsonDocument::fromJson(
            QByteArray::fromStdString(chipcae::screen::power_rules_v1(request.toStdString())))
            .object();
    for (const QString key : {"ok", "case", "rows", "total_W", "errors"})
        state_[key] = result[key];
    valid_ = result["ok"].toBool();
    if (valid_) {
        candidate_ = result["case"].toObject();
        raw_.clear();
        QJsonArray materials, layers;
        for (auto m : candidate_["materials"].toArray())
            materials.append(m.toObject()["material_id"]);
        QStringList ids;
        for (auto m : materials)
            ids.append(m.toString());
        std::sort(ids.begin(), ids.end(), [](const QString& a, const QString& b) {
            return a.toUtf8() < b.toUtf8();
        });
        materials = {};
        for (auto id : ids)
            materials.append(id);
        for (auto l : candidate_["layers"].toArray())
            layers.append(l.toObject()["layer_id"]);
        state_["material_ids"] = materials;
        state_["layer_ids"] = layers;
        if (edit["op"] == "move") {
            for (auto d : candidate_["dies"].toArray())
                if (d.toObject()["die_id"] == edit["die_id"])
                    for (auto s : d.toObject()["spots"].toArray())
                        if (s.toObject()["spot_id"] == edit["spot_id"]) {
                            auto spot = s.toObject();
                            spot["die_id"] = edit["die_id"];
                            state_["active_spot"] = spot;
                        }
        }
    }
}
void RevisionEditorWidget::dispatch(const QJsonObject& incoming) {
    const auto event = ports_.translate_event ? ports_.translate_event(incoming) : incoming;
    const auto action = event["action"].toString();
    state_["last_user_action"] = action;
    if (action == "edit") {
        invalidate();
        auto edit = event;
        edit.remove("action");
        // A UI selection is not part of a set operation in screen-power/1.
        if (edit["op"] == "set")
            edit.remove("spot_id");
        if (edit["op"] == "set" && !edit.contains("distribution"))
            edit["distribution"] = QJsonValue::Null;
        apply(edit);
    } else if (action == "load_candidate_utf8") {
        invalidate();
        raw_ = event["raw"].toString();
        apply(QJsonObject{{"op", "validate"}});
    } else if (action.startsWith("change_")) {
        invalidate();
    } else if (action == "preview") {
        state_["confirmed"] = false;
        preview_ = {};
        if (checker_lock_ != lock)
            return;
        if (event.contains("checker_lock_sha256") && event["checker_lock_sha256"] != lock)
            return;
        if (!valid_)
            return;
        apply(QJsonObject{{"op", "validate"}});
        if (valid_ && ports_.preview) {
            preview_request_ =
                event["request_id"].toString(QUuid::createUuid().toString(QUuid::WithoutBraces));
            ports_.preview(QJsonObject{{"request_id", preview_request_},
                                       {"generation", generation_},
                                       {"case", candidate_}});
        }
    } else if (action == "preview_reply") {
        if (valid_ && !preview_request_.isEmpty() &&
            preview_request_ == event["request_id"].toString() &&
            event["generation"].toInt() == generation_ && ports_.canonical_preview) {
            const auto snapshot = event["snapshot"].toObject();
            // An accepted receipt must match this exact, nonblank design identity.
            if (snapshot.value("design_id").toString().trimmed().isEmpty())
                return;
            const auto bytes = ports_.canonical_preview(snapshot);
            const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
            if (!bytes.isEmpty() &&
                QString::fromLatin1(digest) == event["preview_sha256"].toString()) {
                preview_ = event;
                // The first verified reply seals this request, including after confirmation.
                preview_request_.clear();
            }
        }
    } else if (action == "confirm") {
        state_["confirmed"] = !preview_.isEmpty();
    } else if (action == "submit") {
        if (!state_["confirmed"].toBool() || preview_.isEmpty() || !ports_.submit)
            return;
        const auto id = event.contains("request_id")
                            ? event["request_id"].toString()
                            : QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (id.trimmed().isEmpty())
            return;
        QJsonObject command{{"request_id", id},
                            {"snapshot", preview_["snapshot"]},
                            {"preview_sha256", preview_["preview_sha256"]},
                            {"case", candidate_}};
        if (submissions_.contains(id)) {
            if (submissions_[id] != command)
                state_["submission_error"] = "REQUEST_CONFLICT";
            return;
        }
        // PortsV1 has no cross-request ordering token. Await one admission decision.
        if (!submit_request_.isEmpty()) {
            state_["submission_error"] = "BUSY";
            return;
        }
        state_.remove("submission_error");
        submissions_.insert(id, command);
        submission_generations_.insert(id, generation_);
        // Bind only a new command, before the port can acknowledge it synchronously.
        submit_request_ = id;
        state_["submit_calls"] = state_["submit_calls"].toInt() + 1;
        state_["confirmed"] = false;
        ports_.submit(command);
    } else if (action == "accepted" || action == "submit_reply") {
        if (submit_request_.isEmpty() || event["request_id"] != submit_request_)
            return;
        const auto generation = submission_generations_.value(submit_request_);
        const auto design =
            submissions_.value(submit_request_).value("snapshot").toObject().value("design_id");
        if ((event.contains("generation") && event["generation"] != generation) ||
            (event.contains("design_id") && event["design_id"] != design))
            return;
        if (action == "submit_reply") {
            // Only explicit pre-acceptance refusals close the pending association.
            if (event["status"] == "BUSY" || event["status"] == "REQUEST_CONFLICT") {
                submit_request_.clear();
                state_["submission_error"] = event["status"];
            }
            return;
        }
        if (!event.contains("generation") || !event.contains("design_id") ||
            design.toString().isEmpty())
            return;
        submit_request_.clear();
        state_["current_version"] = event["design_id"];
        state_["old_field_current"] = false;
        state_["active_field"] = QJsonValue::Null;
    } else if (action == "read_history") {
        if (event["result_id"] == initial_["result_id"]) {
            state_["history_result_id"] = initial_["result_id"];
            state_["history_summary"] = initial_["numerical_summary"];
        }
    } else if (action == "trial_limit") {
        if (!event["limit_C"].isDouble() || event["assessment_id"].toString().isEmpty())
            return;
        double margin = event["limit_C"].toDouble() -
                        initial_["numerical_summary"].toObject()["peak_C"].toDouble();
        if (!std::isfinite(margin))
            return;
        state_["assessment_id"] = event["assessment_id"];
        state_["assessment_status"] = QString::fromUtf8("未确认");
        state_["margin_text"] = (margin < 0 ? QString::fromUtf8("−") : QString("+")) +
                                QString::number(std::abs(margin), 'f', 3) + " K";
    }
}
QJsonObject RevisionEditorWidget::observe() const {
    return state_;
}
} // namespace chipcae::desktop::editor_v1
