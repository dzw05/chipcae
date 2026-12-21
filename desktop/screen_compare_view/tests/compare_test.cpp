#include "CompareView.hpp"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QSurfaceFormat>
#include <QTableWidget>
#include <QVTKOpenGLNativeWidget.h>
#include <bit>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <sys/resource.h>
#include <vtkCamera.h>
#include <vtkDataArray.h>
#include <vtkDataSetMapper.h>
#include <vtkImageData.h>
#include <vtkMapper.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkRenderWindow.h>
#include <vtkRenderer.h>
#include <vtkRendererCollection.h>
#include <vtkScalarBarActor.h>
#include <vtkScalarsToColors.h>
using namespace chipcae::desktop::screen_compare_v1;
namespace {
int checks = 0, failures = 0, cases = 0;
void check(bool ok, const QString& message) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << message.toStdString() << '\n';
    }
}
QJsonObject load(const QString& stem) {
    QFile file(QStringLiteral(FIXTURE_DIR) + "/compare-" + stem + ".json");
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("fixture open failed");
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject())
        throw std::runtime_error("invalid fixture");
    return doc.object();
}
struct Port : CompareViewPort {
    QJsonObject record;
    void locate(const QJsonObject& value) override { record = value; }
};
void label(CompareView& view, const QString& name, const QString& text) {
    auto* widget = view.findChild<QLabel*>(name);
    check(widget && widget->text() == text && widget->textFormat() == Qt::PlainText,
          name + " exact text");
}
void visible(CompareView& view, const QString& name, bool want) {
    auto* widget = view.findChild<QWidget*>(name);
    check(widget && widget->isVisibleTo(&view) == want, name + " visibility");
}
bool bits(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}
void moving() {
    ++cases;
    Port l, r;
    CompareView view(l, r);
    auto input = load("moving-source"), expected = load("moving-source.expected");
    check(view.setModel(input).accepted, "moving-source accepted");
    view.show();
    QApplication::processEvents();
    const auto labels = expected["labels"].toObject();
    for (auto it = labels.begin(); it != labels.end(); ++it)
        label(view, it.key(), it.value().toString());
    const auto flags = expected["visible"].toObject();
    for (auto it = flags.begin(); it != flags.end(); ++it)
        visible(view, it.key(), it.value().toBool());
    auto* table = view.findChild<QTableWidget*>("dieTable");
    check(table && table->rowCount() >= 2, "per-die table retains primary and neighbor rows");
    check(table && table->editTriggers() == QAbstractItemView::NoEditTriggers,
          "die identities and provenance cannot be edited");
    if (table) {
        bool found = false;
        for (int row = 0; row < table->rowCount(); ++row)
            for (int col = 0; col < table->columnCount(); ++col)
                if (table->item(row, col) && table->item(row, col)->text() == "DieB")
                    found = true;
        check(found, "neighbor identity appears in per-die table");
    }
    check(view.snapshot()["eligible"] == false, "synthetic screening remains ineligible");
}
void markup() {
    Port l, r;
    CompareView view(l, r);
    auto input = load("missing-evidence");
    input["readings"] = "<b>42 &amp; 43</b>";
    check(view.setModel(input).accepted, "markup accepted");
    label(view, "readings", "<b>42 &amp; 43</b>");
}
void missing() {
    ++cases;
    auto input = load("missing-evidence"), expected = load("missing-evidence.expected");
    const QStringList names{"meshChanged", "missingSameSide", "insufficientEvidence"};
    auto variants = input["cases"].toArray();
    for (qsizetype i = 0; i < variants.size(); ++i) {
        Port l, r;
        CompareView view(l, r);
        input["missing"] = variants[i];
        check(view.setModel(input).accepted, "missing-evidence accepted");
        view.show();
        QApplication::processEvents();
        auto vector = expected["vectors"].toArray()[i].toArray();
        for (qsizetype j = 0; j < names.size(); ++j)
            visible(view, names[j], vector[j].toBool());
        label(view, "readings", expected["readings"].toString());
        visible(view, "qualified", false);
        visible(view, "temperatureLimitMissing", true);
    }
}
void shared() {
    ++cases;
    Port l, r;
    CompareView view(l, r);
    auto input = load("shared-location"), expected = load("shared-location.expected");
    check(view.setModel(input).accepted, "shared-location accepted");
    view.show();
    QApplication::processEvents();
    check(view.findChildren<QVTKOpenGLNativeWidget*>().size() == 2, "two real QVTK panes");
    for (bool right : {false, true}) {
        vtkNew<vtkImageData> field;
        field->SetDimensions(2, 2, 2);
        check(!view.bindField(right,
                              input[right ? "right" : "left"].toObject()["result_id"].toString(),
                              field)
                   .accepted,
              "scalars required");
        field->AllocateScalars(VTK_UNSIGNED_CHAR, 1);
        field->GetPointData()->GetScalars()->FillComponent(0, 60);
        const auto id = input[right ? "right" : "left"].toObject()["result_id"].toString();
        check(!view.bindField(right, "wrong", field).accepted, "result association required");
        for (vtkIdType count : {vtkIdType(7), vtkIdType(9)}) {
            field->GetPointData()->GetScalars()->SetNumberOfTuples(count);
            check(!view.bindField(right, id, field).accepted, "tuple mismatch rejected");
            check(!vtkDataSetMapper::SafeDownCast(view.mapper(right))->GetInput(),
                  "invalid first binding leaves mapper empty");
        }
        field->GetPointData()->GetScalars()->SetNumberOfTuples(8);
        field->GetPointData()->GetScalars()->FillComponent(0, 60);
        check(view.bindField(right, id, field).accepted, "field binding accepted");
        view.locate(input["probe"].toObject());
        auto panes = view.findChildren<QVTKOpenGLNativeWidget*>();
        auto* camera = panes[right ? 1 : 0]
                           ->renderWindow()
                           ->GetRenderers()
                           ->GetFirstRenderer()
                           ->GetActiveCamera();
        camera->SetPosition(12.0, 23.0, 34.0);
        double focal[3], position[3];
        camera->GetFocalPoint(focal);
        camera->GetPosition(position);
        check(view.bindField(right, id, field).accepted, "field rebinding idempotent");
        for (int axis = 0; axis < 3; ++axis) {
            check(bits(camera->GetFocalPoint()[axis], focal[axis]),
                  "same field preserves located focal point");
            check(bits(camera->GetPosition()[axis], position[axis]),
                  "same field preserves user camera position");
        }
        vtkNew<vtkImageData> conflict;
        conflict->SetDimensions(2, 2, 2);
        conflict->AllocateScalars(VTK_DOUBLE, 1);
        check(!view.bindField(right, id, conflict).accepted, "conflicting field rejected");
        check(vtkDataSetMapper::SafeDownCast(view.mapper(right))->GetInput() == field.GetPointer(),
              "mapper retains field");
    }
    view.locate(input["probe"].toObject());
    for (auto* port : {&l, &r}) {
        auto coordinates = port->record["coordinate"].toArray();
        check(coordinates.size() == 3, "engineering coordinate delivered");
        if (coordinates.size() == 3)
            for (qsizetype i = 0; i < 3; ++i)
                check(
                    bits(coordinates[i].toDouble(), expected["coordinate"].toArray()[i].toDouble()),
                    "coordinate binary64");
        check(port->record["location"].toObject() ==
                  expected[port == &l ? "left" : "right"].toObject(),
              "side location record");
    }
    for (bool right : {false, true}) {
        auto* mapper = view.mapper(right);
        auto* bar = view.scalarBar(right);
        check(mapper && bar, "real VTK mapper and scalar bar exist");
        if (mapper && bar) {
            auto* lut = mapper->GetLookupTable();
            check(lut && bar->GetLookupTable() == lut, "mapper and bar share lookup table");
            check(mapper->GetScalarVisibility() != 0, "scalar mapping enabled");
            check(mapper->GetColorMode() == VTK_COLOR_MODE_MAP_SCALARS,
                  "unsigned byte scalars use thermal lookup table");
            auto* range = mapper->GetScalarRange();
            check(bits(range[0], 20.0) && bits(range[1], 100.0), "fixed mapper range");
            if (lut)
                check(bits(lut->GetRange()[0], 20.0) && bits(lut->GetRange()[1], 100.0),
                      "fixed lookup range");
            check(QString::fromUtf8(bar->GetTitle()) == QStringLiteral("°C"), "scalar bar unit");
        }
    }
    check(view.snapshot()["scale"] == expected["scale"], "scale unit range provenance");
    view.selectBaseline(input["switchTo"].toString());
    const auto state = view.snapshot();
    for (const auto& key : {"baseline", "selection", "leftResult", "rightResult"})
        check(state[key] == expected[key], QString("baseline switch ") + key);
    check(state["submit_calls"].isDouble() && state["submit_calls"].toInt() == 0,
          "submit calls zero");
    check(state["solve_calls"].isDouble() && state["solve_calls"].toInt() == 0, "solve calls zero");
}
void validation() {
    Port l, r;
    CompareView view(l, r);
    auto valid = load("moving-source");
    check(view.setModel(valid).accepted, "initial valid model");
    const auto before = view.snapshot();
    view.locate({});
    view.locate({{"object_id", "unbound"}});
    check(l.record.isEmpty() && r.record.isEmpty(), "no probe means no location dispatch");
    check(view.setModel(valid).accepted, "identical binding idempotent");
    check(view.snapshot() == before, "idempotent binding preserves state");
    {
        auto model = valid;
        model.remove("baselines");
        CompareView fresh(l, r);
        check(fresh.setModel(model).accepted, "model without baselines accepted");
        const auto state = fresh.snapshot();
        fresh.selectBaseline("absent");
        check(fresh.snapshot() == state, "missing baseline selection preserves state");
        check(fresh.setModel(model).accepted, "same model after missing baseline accepted");
        check(fresh.snapshot() == state, "same model preserves missing baseline state");
    }
    const auto die = valid["dies"].toArray()[0].toObject();
    const QStringList defects{"empty-dies",
                              "duplicate-key",
                              "enum-case",
                              "missing-layer",
                              "missing-material",
                              "missing-reference",
                              "wrong-side",
                              "block-order",
                              "negative-volume",
                              "overflow",
                              "nan",
                              "inf",
                              "identity-conflict"};
    for (const auto& defect : defects) {
        auto bad = valid;
        auto changed = die;
        if (defect == "empty-dies")
            bad["dies"] = QJsonArray{};
        if (defect == "duplicate-key")
            bad["dies"] = QJsonArray{die, die};
        if (defect == "enum-case") {
            auto side = bad["left"].toObject();
            side["purpose"] = "Baseline";
            bad["left"] = side;
        }
        if (defect == "missing-layer")
            bad["layers"] = QJsonArray{};
        if (defect == "missing-material")
            bad["materials"] = QJsonArray{};
        if (defect == "missing-reference") {
            auto side = bad["left"].toObject();
            side.remove("result_id");
            bad["left"] = side;
        }
        if (defect == "wrong-side")
            bad["probe"] = QJsonObject{
                {"material_side", "Cu"}, {"read_method", "cell"}, {"result_id", "unknown"}};
        if (defect == "block-order") {
            changed["block_id"] = 0;
            changed["die_id"] = "DieB";
            bad["dies"] = QJsonArray{die, changed};
        }
        if (defect == "negative-volume") {
            changed["volume"] = -1.0;
            bad["dies"] = QJsonArray{changed};
        }
        if (defect == "overflow")
            bad["dimensions"] = QJsonArray{2147483647, 2147483647, 2147483647};
        // JSON cannot represent nonfinite doubles: string encodings must also be rejected.
        if (defect == "nan" || defect == "inf") {
            changed["volume"] = defect == "nan" ? "NaN" : "Infinity";
            bad["dies"] = QJsonArray{changed};
        }
        if (defect == "identity-conflict")
            bad["oldPoint"] = "different content under same result identity";
        auto result = view.setModel(bad);
        check(!result.accepted, "reject " + defect);
        const QString path = defect == "empty-dies"          ? "dies"
                             : defect == "duplicate-key"     ? "dies.die_id"
                             : defect == "enum-case"         ? "left.purpose"
                             : defect == "missing-layer"     ? "layers"
                             : defect == "missing-material"  ? "materials"
                             : defect == "missing-reference" ? "left.result_id"
                             : defect == "wrong-side"        ? "probe"
                             : defect == "block-order"       ? "dies.block_id"
                             : defect == "overflow"          ? "dimensions"
                             : defect == "identity-conflict" ? "identity"
                                                             : "dies.volume";
        check(result.path == path && !result.reason.isEmpty(), "diagnostic field path " + defect);
        if (defect != "identity-conflict") {
            CompareView unbound(l, r);
            auto fresh = unbound.setModel(bad);
            check(!fresh.accepted && fresh.path == path, "unbound rejection " + defect);
        }
        check(view.snapshot() == before, "atomic rejection " + defect);
    }
    for (auto side : {"left", "right"}) {
        for (const auto& cell : {QJsonValue(), QJsonValue(-1), QJsonValue(0.5), QJsonValue("0")}) {
            auto bad = load("shared-location");
            auto probe = bad["probe"].toObject();
            auto location = probe[side].toObject();
            location["cell"] = cell;
            probe[side] = location;
            bad["probe"] = probe;
            CompareView fresh(l, r);
            auto result = fresh.setModel(bad);
            check(!result.accepted && result.path == QString("probe.") + side + ".cell",
                  "invalid cell rejected");
        }
    }
    {
        auto model = load("shared-location");
        auto dies = model["dies"].toArray();
        auto copper = dies[0].toObject();
        copper["die_id"] = "Copper";
        copper["block_id"] = 99;
        copper["material"] = "Cu";
        dies.append(copper);
        model["dies"] = dies;
        model["materials"] = QJsonArray{"Si", "Cu"};
        CompareView fresh(l, r);
        check(fresh.setModel(model).accepted, "both materials accepted");
        auto probe = model["probe"].toObject();
        probe["material_side"] = "Cu";
        model["probe"] = probe;
        CompareView wrong(l, r);
        auto result = wrong.setModel(model);
        check(!result.accepted && result.path == "probe", "object material mismatch rejected");
    }
    CompareView noScale(l, r);
    check(noScale.setModel(valid).accepted, "no scale model");
    check(!noScale.mapper(false)->GetScalarVisibility() &&
              !noScale.mapper(true)->GetScalarVisibility(),
          "no scale disables scalar coloring");
    auto different = valid;
    auto other = die;
    other["die_id"] = "diea";
    other["block_id"] = 2;
    different["dies"] = QJsonArray{die, other};
    Port pl, pr;
    CompareView positive(pl, pr);
    check(positive.setModel(different).accepted,
          "case distinct identities zero power empty sources accepted");
    check(positive.snapshot()["dies"].toArray().size() == 2,
          "zero power empty sources retain both geometries");
}
} // namespace
int main(int argc, char** argv) {
    const auto start = std::chrono::steady_clock::now();
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    try {
        moving();
        missing();
        markup();
        shared();
        validation();
    } catch (const std::exception& e) {
        check(false, QString("exception: ") + e.what());
    }
    check(cases == 3, "all three acceptance cases executed");
    check(checks > 0, "nonempty assertions");
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    const auto seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::ofstream metrics("compare-metrics.json");
    metrics << "{\"phase\":\"acceptance\",\"seconds\":" << seconds
            << ",\"peak_rss_kib\":" << usage.ru_maxrss << ",\"swap_count\":" << usage.ru_nswap
            << ",\"input_cases\":" << cases << ",\"assertions\":" << checks
            << ",\"failures\":" << failures
            << ",\"exchange_bytes\":0,\"engineering_status\":\"UNVERIFIED\"}\n";
    std::cout << "cases=" << cases << " assertions=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
