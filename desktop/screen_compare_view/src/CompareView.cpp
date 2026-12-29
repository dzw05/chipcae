#include "CompareView.hpp"

#include "NeighborDie.hpp"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QSet>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QVTKOpenGLNativeWidget.h>
#include <cmath>
#include <limits>
#include <vtkActor.h>
#include <vtkCamera.h>
#include <vtkDataArray.h>
#include <vtkDataSet.h>
#include <vtkDataSetMapper.h>
#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkLookupTable.h>
#include <vtkPointData.h>
#include <vtkRenderer.h>
#include <vtkScalarBarActor.h>
#include <vtkSmartPointer.h>
namespace chipcae::desktop::screen_compare_v1 {
struct CompareView::Impl {
    CompareViewPort* ports[2];
    QJsonObject input, state;
    QVBoxLayout* layout;
    QWidget* content = nullptr;
    vtkSmartPointer<vtkDataSetMapper> maps[2];
    vtkSmartPointer<vtkScalarBarActor> bars[2];
    vtkSmartPointer<vtkRenderer> renderers[2];
    vtkSmartPointer<vtkActor> actors[2];
};
CompareView::CompareView(CompareViewPort& l, CompareViewPort& r) : impl(std::make_unique<Impl>()) {
    impl->ports[0] = &l;
    impl->ports[1] = &r;
    impl->layout = new QVBoxLayout(this);
}
CompareView::~CompareView() = default;
ValidationResult CompareView::setModel(const QJsonObject& m) {
    auto reject = [](QString path, QString reason) {
        return ValidationResult{false, path, reason};
    };
    if (m["schema"] != "screen_compare_view/1")
        return reject("schema", "unsupported version");
    for (auto side : {"left", "right"}) {
        auto s = m[side].toObject();
        for (auto key : {"result_id", "version", "purpose", "source"})
            if (!s[key].isString() || s[key].toString().isEmpty())
                return reject(QString(side) + "." + key, "required identity");
        if (s["purpose"] != "baseline" && s["purpose"] != "candidate")
            return reject(QString(side) + ".purpose", "unknown purpose");
    }
    if (m["layers"].toArray().isEmpty())
        return reject("layers", "required layers");
    if (m["materials"].toArray().isEmpty())
        return reject("materials", "required materials");
    auto dies = m["dies"].toArray();
    if (dies.isEmpty())
        return reject("dies", "required geometry");
    QSet<QString> ids;
    double previous = -1;
    for (auto v : dies) {
        auto d = v.toObject();
        auto id = d["die_id"].toString();
        if (id.isEmpty() || ids.contains(id))
            return reject("dies.die_id", "duplicate or missing identity");
        ids.insert(id);
        auto block = d["block_id"];
        if (!block.isDouble() || block.toDouble() <= previous ||
            std::floor(block.toDouble()) != block.toDouble())
            return reject("dies.block_id", "strict numeric order required");
        previous = block.toDouble();
        if (!m["layers"].toArray().contains(d["layer"]))
            return reject("dies.layer", "missing reference");
        if (!m["materials"].toArray().contains(d["material"]))
            return reject("dies.material", "missing reference");
        for (auto key : {"volume", "power"})
            if (!d[key].isDouble() || !std::isfinite(d[key].toDouble()) || d[key].toDouble() < 0)
                return reject(QString("dies.") + key, "invalid finite nonnegative quantity");
    }
    if (m.contains("dimensions")) {
        auto dims = m["dimensions"].toArray();
        std::size_t n = 1;
        if (dims.size() != 3)
            return reject("dimensions", "three dimensions required");
        for (auto v : dims) {
            double x = v.toDouble(-1);
            if (!v.isDouble() || !std::isfinite(x) || x <= 0 || std::floor(x) != x ||
                x > double(std::numeric_limits<int>::max()) ||
                n > std::numeric_limits<std::size_t>::max() / static_cast<std::size_t>(x))
                return reject("dimensions", "size overflow or invalid dimension");
            n *= static_cast<std::size_t>(x);
        }
    }
    if (m.contains("probe")) {
        auto p = m["probe"].toObject();
        bool materialMatches = false;
        for (auto value : dies) {
            const auto die = value.toObject();
            if (die["die_id"] == p["object_id"] && die["material"] == p["material_side"])
                materialMatches = true;
        }
        if (!ids.contains(p["object_id"].toString()) || !materialMatches ||
            p["read_method"] != "cell" || p["coordinate"].toArray().size() != 3)
            return reject("probe", "invalid object, material side or read method");
        for (auto c : p["coordinate"].toArray())
            if (!c.isDouble() || !std::isfinite(c.toDouble()))
                return reject("probe.coordinate", "finite coordinate required");
        for (auto side : {"left", "right"}) {
            const auto cell = p[side].toObject().value("cell");
            const double index = cell.toDouble(-1);
            if (!cell.isDouble() || !std::isfinite(index) || index < 0 ||
                std::floor(index) != index)
                return reject(QString("probe.") + side + ".cell", "nonnegative integer required");
            if (p[side].toObject()["result_id"] != m[side].toObject()["result_id"])
                return reject(QString("probe.") + side, "wrong result association");
        }
    }
    QString neighborText;
    if (m.contains("neighbor_basis")) {
        // S4b: optional, architect-signed, field names frozen.
        if (!m["neighbor_basis"].isObject())
            return reject("neighbor_basis", "object required");
        const auto nb = m["neighbor_basis"].toObject();
        const QStringList keys{"rule", "gap_m", "ties", "status", "reason"};
        if (nb.size() != keys.size())
            return reject("neighbor_basis", "exactly rule, gap_m, ties, status, reason");
        for (const auto& k : keys)
            if (!nb.contains(k))
                return reject("neighbor_basis", "exactly rule, gap_m, ties, status, reason");
        if (nb["rule"] != QString::fromLatin1(kNeighborRule))
            return reject("neighbor_basis.rule", "unsigned rule");
        const auto status = nb["status"].toString();
        if (!nb["ties"].isArray())
            return reject("neighbor_basis.ties", "array required");
        const auto ties = nb["ties"].toArray();
        const bool hasNeighbor = m["neighbor"].isString() && !m["neighbor"].toString().isEmpty();
        if (m.contains("neighbor") && !m["neighbor"].isString())
            return reject("neighbor", "identity string required");
        if (status == "ok") {
            const auto gap = nb["gap_m"];
            if (!gap.isDouble() || !std::isfinite(gap.toDouble()) || gap.toDouble() < 0)
                return reject("neighbor_basis.gap_m", "finite nonnegative metres required");
            if (!nb["reason"].isNull())
                return reject("neighbor_basis.reason", "null when ok");
            if (!hasNeighbor)
                return reject("neighbor", "identity required when ok");
            const QByteArray chosen = m["neighbor"].toString().toUtf8();
            QSet<QString> tieIds;
            for (auto t : ties) {
                if (!t.isString() || t.toString().isEmpty() || tieIds.contains(t.toString()))
                    return reject("neighbor_basis.ties", "distinct identity strings required");
                tieIds.insert(t.toString());
                if (t.toString().toUtf8() <= chosen)
                    return reject("neighbor_basis.ties", "byte-order tie break violated");
            }
            neighborText =
                QString::fromUtf8("几何最近（间距 %1 m）").arg(gap.toDouble(), 0, 'g', 17);
            if (!ties.isEmpty()) {
                QStringList others;
                for (auto t : ties)
                    others << t.toString();
                neighborText += QString::fromUtf8("；并列：") + others.join(", ");
            }
        } else if (status == "not-in-die" || status == "single-die" || status == "unavailable") {
            if (!nb["gap_m"].isNull() || !ties.isEmpty() || hasNeighbor)
                return reject("neighbor_basis", "no neighbor, gap or ties unless ok");
            const auto reason = nb["reason"];
            if (status == "unavailable" && (!reason.isString() || reason.toString().isEmpty()))
                return reject("neighbor_basis.reason", "reason required when unavailable");
            if (!reason.isNull() && !reason.isString())
                return reject("neighbor_basis.reason", "string or null");
            if (status == "not-in-die")
                neighborText = QString::fromUtf8("不适用：新峰不在 die 内");
            else if (status == "single-die")
                neighborText = QString::fromUtf8("无相邻 die");
            else
                neighborText = QString::fromUtf8("相邻 die 不可用：") + reason.toString();
        } else {
            return reject("neighbor_basis.status", "unknown status");
        }
    }
    auto scale = m["scale"].toObject();
    if (m.contains("scale") &&
        (!scale["minimum"].isDouble() || !scale["maximum"].isDouble() ||
         !std::isfinite(scale["minimum"].toDouble()) ||
         !std::isfinite(scale["maximum"].toDouble()) ||
         scale["minimum"].toDouble() >= scale["maximum"].toDouble() ||
         scale["unit"].toString().isEmpty() || scale["source"].toString().isEmpty()))
        return reject("scale", "explicit finite range and provenance required");
    if (!impl->input.isEmpty() && m != impl->input && m["left"] == impl->input["left"] &&
        m["right"] == impl->input["right"])
        return reject("identity", "different content under bound identities");
    if (m == impl->input)
        return {true, {}, {}};
    auto* content = new QWidget(this);
    auto* rows = new QVBoxLayout(content);
    auto label = [&](QString name, QString text, bool shown = true) {
        auto* l = new QLabel(text, content);
        l->setTextFormat(Qt::PlainText);
        l->setObjectName(name);
        rows->addWidget(l);
        l->setVisible(shown);
    };
    for (auto side : {"left", "right"})
        for (auto key : {"result_id", "version", "purpose", "source"})
            label(QString(side) + "." + key, m[side].toObject()[key].toString());
    for (auto key : {"oldPoint", "newPeak", "neighbor", "readings"})
        label(key, m[key].toString(), m.contains(key));
    label("neighborBasis", neighborText, m.contains("neighbor_basis"));
    label("improvement", {}, false);
    label("qualified", {}, false);
    label("temperatureLimitMissing",
          "缺温限",
          m["temperatureLimit"].isNull() || m["temperatureLimit"].isUndefined());
    auto missing = m["missing"].toObject();
    label("meshChanged", "换网", missing["meshChanged"].toBool());
    label("missingSameSide", "缺同侧点", missing["missingSameSide"].toBool());
    label("insufficientEvidence", "证据不足", missing["insufficientEvidence"].toBool());
    auto* table = new QTableWidget(content);
    table->setObjectName("dieTable");
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setColumnCount(2);
    table->setHorizontalHeaderLabels({"die_id", "role"});
    // With neighbor_basis present, an empty neighbor adds no row (status != ok).
    const bool neighborRow = m.contains("neighbor") &&
                             (!m.contains("neighbor_basis") || !m["neighbor"].toString().isEmpty());
    table->setRowCount(static_cast<int>(dies.size()) + (neighborRow ? 1 : 0));
    int row = 0;
    for (auto d : dies) {
        table->setItem(row, 0, new QTableWidgetItem(d.toObject()["die_id"].toString()));
        table->setItem(row++, 1, new QTableWidgetItem("provided geometry"));
    }
    if (neighborRow) {
        table->setItem(row, 0, new QTableWidgetItem(m["neighbor"].toString()));
        table->setItem(row, 1, new QTableWidgetItem("neighbor identity only"));
    }
    rows->addWidget(table);
    auto* panes = new QHBoxLayout;
    rows->addLayout(panes);
    for (int i = 0; i < 2; ++i) {
        auto* pane = new QVTKOpenGLNativeWidget(content);
        pane->setMinimumSize(160, 120);
        panes->addWidget(pane);
        auto window = vtkSmartPointer<vtkGenericOpenGLRenderWindow>::New();
        pane->setRenderWindow(window);
        impl->renderers[i] = vtkSmartPointer<vtkRenderer>::New();
        window->AddRenderer(impl->renderers[i]);
        impl->maps[i] = vtkSmartPointer<vtkDataSetMapper>::New();
        impl->bars[i] = vtkSmartPointer<vtkScalarBarActor>::New();
        impl->actors[i] = vtkSmartPointer<vtkActor>::New();
        impl->actors[i]->SetMapper(impl->maps[i]);
        impl->renderers[i]->AddActor(impl->actors[i]);
        impl->maps[i]->ScalarVisibilityOff();
        if (!scale.isEmpty()) {
            auto lut = vtkSmartPointer<vtkLookupTable>::New();
            double lo = scale["minimum"].toDouble(), hi = scale["maximum"].toDouble();
            lut->SetRange(lo, hi);
            lut->Build();
            impl->maps[i]->SetColorModeToMapScalars();
            impl->maps[i]->SetLookupTable(lut);
            impl->maps[i]->SetScalarRange(lo, hi);
            impl->maps[i]->ScalarVisibilityOn();
            impl->bars[i]->SetLookupTable(lut);
            impl->bars[i]->SetTitle(scale["unit"].toString().toUtf8().constData());
            impl->renderers[i]->AddViewProp(impl->bars[i]);
        }
    }
    delete impl->content;
    impl->content = content;
    impl->layout->addWidget(content);
    impl->input = m;
    impl->state = m;
    impl->state["eligible"] = false;
    impl->state["submit_calls"] = 0;
    impl->state["solve_calls"] = 0;
    impl->state["leftResult"] = m["left"].toObject()["result_id"];
    impl->state["rightResult"] = m["right"].toObject()["result_id"];
    return {true, {}, {}};
}
ValidationResult CompareView::bindField(bool right, const QString& resultId, vtkDataSet* field) {
    const int i = right ? 1 : 0;
    if (!field || !impl->maps[i] ||
        impl->state[right ? "rightResult" : "leftResult"].toString() != resultId ||
        !field->GetPointData()->GetScalars())
        return {false, "field", "bound result and point scalars required"};
    if (field->GetPointData()->GetScalars()->GetNumberOfTuples() != field->GetNumberOfPoints())
        return {false, "field", "point scalar tuple count mismatch"};
    auto* previous = impl->maps[i]->GetInput();
    if (previous && previous != field)
        return {false, "field", "conflicting field binding"};
    if (previous == field)
        return {true, {}, {}};
    impl->maps[i]->SetInputData(field);
    impl->renderers[i]->ResetCamera();
    impl->renderers[i]->GetRenderWindow()->Render();
    return {true, {}, {}};
}
void CompareView::locate(const QJsonObject& p) {
    if (p != impl->input.value("probe").toObject() || p.isEmpty())
        return;
    for (int i = 0; i < 2; ++i) {
        auto c = p["coordinate"].toArray();
        impl->renderers[i]->GetActiveCamera()->SetFocalPoint(
            c[0].toDouble(), c[1].toDouble(), c[2].toDouble());
        impl->renderers[i]->GetRenderWindow()->Render();
        impl->ports[i]->locate(
            {{"coordinate", p["coordinate"]}, {"location", p[i ? "right" : "left"]}});
    }
}
void CompareView::selectBaseline(const QString& key) {
    if (impl->input.value("baselines").toArray().contains(key))
        impl->state["baseline"] = key;
}
QJsonObject CompareView::snapshot() const {
    return impl->state;
}
vtkMapper* CompareView::mapper(bool right) const {
    return impl->maps[right ? 1 : 0];
}
vtkScalarBarActor* CompareView::scalarBar(bool right) const {
    return impl->bars[right ? 1 : 0];
}
} // namespace chipcae::desktop::screen_compare_v1
