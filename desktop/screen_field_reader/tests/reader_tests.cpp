#include "screen_field_reader/v1/Reader.hpp"
#include "screen_field_reader/v1/ResultSessionAdapter.hpp"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <algorithm>
#include <bit>
#include <filesystem>
#include <functional>
#include <iostream>
#include <set>
#include <stdexcept>
#include <vtkDataObject.h>

using namespace screen_field_reader::v1;
namespace {
int failures = 0;
int executed = 0;
std::uint64_t exchangeBytes = 0;
void check(bool condition, const QString& why) {
    if (!condition) {
        ++failures;
        if (failures <= 100)
            std::cerr << "ASSERTION FAILED: " << why.toStdString() << '\n';
    }
}
QJsonObject json(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("fixture missing: " + path.toStdString());
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject())
        throw std::runtime_error("invalid test fixture: " + path.toStdString());
    return doc.object();
}
std::uint64_t bits(const QJsonValue& value) {
    bool ok = false;
    const auto result = value.toString().toULongLong(&ok, 16);
    if (!ok)
        throw std::runtime_error("invalid expected f8 bits");
    return result;
}
FieldBinding binding(const QJsonObject& b) {
    return {b["result_id"].toString(),
            b["attempt_id"].toString(),
            b["generation"].toString(),
            b["native_version"].toString(),
            b["selection_mesh_sig"].toString(),
            b["native_mesh_sig"].toString(),
            b["method"].toString(),
            b["capability_version"].toString(),
            b["die_id"].toString(),
            b["material_side"].toString(),
            b["read_method"].toString()};
}
PublishedResultContext context(const QString& dir) {
    const auto trusted = json(dir + "/trusted.json");
    return {dir,
            json(dir + "/publication.json"),
            json(dir + "/preview.json"),
            trusted["confirmed_preview_sha256"].toString(),
            binding(trusted["binding"].toObject())};
}
// B is external to N3. Record every revalidation with complete arguments. No solve service exists.
struct LivePort final : LiveQueryPort {
    QString currentSession = "session-current";
    Diagnostic response;
    int validations = 0, submits = 0;
    std::vector<FieldBinding> seen;
    Diagnostic validate(const FieldBinding& value, const QString& session) override {
        ++validations;
        seen.push_back(value);
        if (session != currentSession)
            return {"STALE_FIELD", "session_id does not match current session"};
        return response;
    }
    void submit() override { ++submits; }
};
void run(const QString& name, const std::function<void()>& body) {
    ++executed;
    const auto before = failures;
    try {
        body();
    } catch (const std::exception& e) {
        check(false, name + ": " + QString::fromUtf8(e.what()));
    }
    std::cout << "CASE " << name.toStdString() << (failures == before ? " PASS" : " FAIL")
              << std::endl;
}
bool seed(SelectionModel& model, const OpenResult& valid, const QJsonObject& expectedBinding) {
    check(valid.field != nullptr,
          "valid stored field must open; got " + valid.error.code + ": " + valid.error.reason);
    if (!valid.field)
        return false;
    check(model.trySelect(valid.field, "Die-A"), "initial selection must succeed");
    const auto snapshot = model.snapshot();
    check(snapshot.dieId == "Die-A" && snapshot.revision == 1 &&
              snapshot.binding == binding(expectedBinding),
          "selection must match independently prewritten before snapshot");
    return true;
}
void dies(const Field& field, const QJsonArray& expected) {
    std::set<QString> actualIds, expectedIds;
    for (const auto& id : expected)
        expectedIds.insert(id.toString());
    for (const auto& die : field.dies()) {
        check(actualIds.insert(die.id).second, "duplicate returned die");
        check(!die.cvIds.empty() && die.volumeM3 > 0, "die retains geometry and CV membership");
        if (die.id == "die-a")
            check(std::bit_cast<std::uint64_t>(die.powerW) == 0,
                  "zero-power die retained with exact +0 f8 bits");
    }
    // Batch the reverse membership check; avoid one HDF open per cell in the 1M path.
    std::vector<std::int64_t> owner(static_cast<std::size_t>(field.cellCount()), -1);
    for (const auto& die : field.dies()) {
        for (const auto id : die.cvIds) {
            check(id < owner.size(), "die CV reference in bounds");
            if (id < owner.size()) {
                check(owner[id] == -1, "unique CV owner");
                owner[id] = die.nativeRegionId;
            }
        }
    }
    for (std::uint64_t begin = 0; begin < field.cellCount(); begin += 65536) {
        const auto count = std::min<std::uint64_t>(65536, field.cellCount() - begin);
        const auto cells = field.readCells(begin, count);
        exchangeBytes += cells.size() * sizeof(Cell);
        check(cells.size() == count, "bounded membership read");
        for (const auto& cell : cells)
            check(cell.cvId < owner.size() && owner[cell.cvId] == cell.nativeRegionId,
                  "die -> region -> CV join is explicit and reversible");
    }
    check(actualIds == expectedIds, "case-sensitive die-ID set includes zero-power die");
}
} // namespace
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (argc != 3)
        return 2;
    const QString root = QString::fromLocal8Bit(argv[1]);
    const QString fixtures = QString::fromLocal8Bit(argv[2]);
    QLocale::setDefault(QLocale(QLocale::German)); // Product formatting must specify its locale.
    Reader reader;
    const auto nonSquare = json(fixtures + "/reader-non-square.json");
    const auto million = json(fixtures + "/reader-million.json");
    const auto negative = json(fixtures + "/reader-unavailable.json");
    const auto good = context(root + "/non-square");
    run("non-square", [&] {
        const auto opened = reader.open(good);
        check(opened.field != nullptr,
              "non-square: published 2x3x4 field opens; " + opened.error.code + ": " +
                  opened.error.reason);
        if (!opened.field)
            return;
        const auto vtk = loadStoredVtk(good);
        check(vtk.object != nullptr,
              "legacy ResultSession open/loadStep returns owned VTK data: " + vtk.error.reason);
        const auto& field = *opened.field;
        const auto expected = nonSquare["expected"].toObject();
        check(field.binding() == binding(expected["binding"].toObject()),
              "result, both signatures, method/version, die, side and read method match exactly");
        check(field.cellCount() == 24, "non-square count is exactly 24");
        const auto axes = expected["axis_bits"].toArray();
        for (std::size_t d = 0; d < 3; ++d) {
            const auto actual = field.axis(d);
            exchangeBytes += actual.size() * sizeof(double);
            const auto wanted = axes[static_cast<int>(d)].toArray();
            check(actual.size() == static_cast<std::size_t>(wanted.size()), "axis length");
            for (std::size_t i = 0;
                 i < actual.size() && i < static_cast<std::size_t>(wanted.size());
                 ++i)
                check(std::bit_cast<std::uint64_t>(actual[i]) == bits(wanted[static_cast<int>(i)]),
                      "every axis f8 bit matches prewritten vector");
        }
        const auto cells = field.readCells(0, 24);
        exchangeBytes += cells.size() * sizeof(Cell);
        const auto expectedCells = expected["cells"].toArray();
        check(cells.size() == 24 && expectedCells.size() == 24, "all 24 cells required");
        for (std::size_t row = 0; row < cells.size() && row < 24; ++row) {
            const auto e = expectedCells[static_cast<int>(row)].toArray();
            const auto& c = cells[row];
            check(c.i == static_cast<std::uint64_t>(e[0].toInteger()) &&
                      c.j == static_cast<std::uint64_t>(e[1].toInteger()) &&
                      c.k == static_cast<std::uint64_t>(e[2].toInteger()) &&
                      c.c == static_cast<std::uint64_t>(e[3].toInteger()) && c.cvId == c.c &&
                      std::bit_cast<std::uint64_t>(c.value) == bits(e[4]) &&
                      c.nativeRegionId == e[5].toInteger(),
                  "prewritten (i,j,k,c,value_bits,region) at cell " + QString::number(row));
        }
        check(field.readCells(24, 1).empty() && field.readCells(23, UINT64_MAX).empty(),
              "out-of-range and overflowing chunks must be rejected");
        dies(field, expected["die_ids"].toArray());
        SelectionModel selection;
        check(selection.trySelect(opened.field, "Die-A"), "select powered die");
        check(selection.trySelect(opened.field, "die-a"), "select case-sensitive zero-power die");
        const auto before = selection.snapshot();
        check(before.dieId == "die-a" && before.revision == 2 &&
                  before.binding.materialSide == "silicon-a" &&
                  before.binding.readMethod == "cv-cell/1",
              "selection preserves zero-power die identity and side");
        check(!selection.trySelect(opened.field, "DIE-A") && selection.snapshot() == before,
              "unknown case-variant die rejected atomically");
    });
    run("review-bindings-and-connectivity", [&] {
        for (const auto* name : {"definition_selection_binding",
                                 "definition_native_binding",
                                 "preview_selection",
                                 "swapped_cells",
                                 "repeated_vertex",
                                 "vertex_order"}) {
            const auto opened = reader.open(context(root + "/" + name));
            check(!opened.field && opened.error.code == "INTEGRITY_FAILED",
                  QString(name) + ": inconsistent binding or geometry rejected");
        }
    });
    run("review-widget-selection", [&] {
        SelectionModel selection;
        const auto opened = reader.open(good);
        seed(selection, opened, nonSquare["binding"].toObject());
        LivePort live;
        ReaderWidget widget(selection, live);
        widget.display(opened, "Die-A");
        check(selection.trySelect(opened.field, "die-a"), "change committed selection");
        check(!widget.queryActive("session-current") && live.validations == 0,
              "mismatched preview cannot authorize previous die");
        widget.display(opened, "die-a");
        check(widget.text() == QStringLiteral("不可用") && !widget.storedAvailable(),
              "summary for another die is unavailable");
        check(!widget.queryActive("session-current"), "unavailable summary cannot authorize query");
        widget.display(opened, "Die-A");
        check(selection.trySelect(opened.field, "Die-A"), "restore matching selection");
        check(widget.queryActive("session-current") &&
                  live.seen.back() == selection.snapshot().binding,
              "matching current selection binding is revalidated");
    });
    const auto cases = negative["cases"].toArray();
    check(cases.size() == 38, "all 38 prewritten negative cases must be present");
    for (const auto& item : cases) {
        const auto expected = item.toObject();
        const auto name = expected["name"].toString();
        run(name, [&] {
            SelectionModel selection;
            const auto initial = reader.open(good);
            seed(selection, initial, nonSquare["binding"].toObject());
            const auto before = selection.snapshot();
            LivePort live;
            if (name == "stale_field")
                live.response = {"STALE_FIELD", "active field generation is stale"};
            ReaderWidget widget(selection, live);
            auto opened = reader.open(context(root + "/" + name));
            if (name == "replacement" && opened.field) {
                // Replace inode after validation; readCells must detect it before exposing bytes.
                const auto path =
                    std::filesystem::path((root + "/replacement/artifacts/audit.h5").toStdString());
                std::filesystem::rename(path, path.string() + ".old");
                std::filesystem::copy_file(path.string() + ".old", path);
                check(opened.field->readCells(0, 1).empty(), "replacement fails closed");
            }
            if (name != "old_session" && name != "stale_field" && name != "replacement") {
                check(!opened.field, name + ": reader rejects invalid stored field");
                check(opened.error.code == expected["code"].toString(),
                      name + ": reader error code");
                check(opened.error.reason == expected["reason"].toString(),
                      name + ": reader error reason");
            }
            widget.display(opened, "Die-A");
            const auto session = name == "old_session" ? "session-old" : "session-current";
            check(!widget.queryActive(session), name + ": active querying disabled");
            check(widget.text() == expected["display"].toString(),
                  name + ": display exactly 不可用");
            const auto diagnostic = widget.diagnostic();
            check(diagnostic.code == expected["code"].toString(),
                  name + ": exact error code, got " + diagnostic.code);
            check(diagnostic.reason == expected["reason"].toString(),
                  name + ": exact error reason");
            check(live.submits == 0, name + ": zero submit calls");
            check(selection.snapshot() == before, name + ": transactional selection unchanged");
            check(!widget.eligible(), name + ": synthetic functional results remain ineligible");
            if (name == "different_axis")
                check(!selection.trySelect(opened.field, "Die-A") && selection.snapshot() == before,
                      "same-count different-axis candidate must not replace selection");
        });
    }
    run("history-and-live-revalidation", [&] {
        SelectionModel selection;
        const auto opened = reader.open(good);
        seed(selection, opened, nonSquare["binding"].toObject());
        LivePort live;
        ReaderWidget widget(selection, live);
        widget.display(opened, "Die-A");
        const auto before = selection.snapshot();
        check(widget.storedAvailable(), "validated persisted history is available");
        check(widget.queryActive("session-current"), "valid injected live port enables query");
        check(widget.queryActive("session-current"), "second query revalidates");
        check(live.validations == 2, "B revalidation occurs for every active query");
        for (const auto& seen : live.seen)
            check(seen == binding(nonSquare["binding"].toObject()), "B receives complete binding");
        live.response = {"STALE_FIELD", "process exited"};
        check(!widget.queryActive("session-current"), "process exit immediately disables query");
        check(live.validations == 3 && widget.storedAvailable(),
              "process exit preserves historical data without promoting liveness");
        check(selection.snapshot() == before && live.submits == 0,
              "history has no solve side effects");
    });
    run("stored-temperature-format", [&] {
        SelectionModel selection;
        LivePort live;
        ReaderWidget widget(selection, live);
        widget.display(reader.open(good), "Die-A");
        // Already converted stored summaries: no second subtraction of 273.15.
        check(widget.text().contains("32.50") && widget.text().contains("30.25") &&
                  widget.text().contains("7.50"),
              "stored Celsius and rise summaries displayed directly");
        for (const auto& v : million["expected"].toObject()["format_vectors"].toArray()) {
            const auto e = v.toObject();
            const auto rawBits = bits(e["bits"]);
            const double raw = std::bit_cast<double>(rawBits);
            check(widget.formatStored(raw, 2) == e["text"].toString(),
                  "prewritten locale-stable text");
            check(std::bit_cast<std::uint64_t>(raw) == rawBits, "format leaves raw f8 unchanged");
        }
    });
    run("million-cells", [&] {
        const auto opened = reader.open(context(root + "/million"));
        check(opened.field != nullptr,
              "million-cell chunked table path opens; " + opened.error.code + ": " +
                  opened.error.reason);
        if (!opened.field)
            return;
        const auto expected = million["expected"].toObject();
        const auto period = expected["value_bits_period"].toArray();
        const auto textPeriod = expected["value_text_period"].toArray();
        check(period.size() == 24 && textPeriod.size() == 24, "complete bit/text period required");
        const auto& field = *opened.field;
        check(field.cellCount() == 1000000, "exactly one million cells");
        SelectionModel selection;
        LivePort live;
        ReaderWidget widget(selection, live);
        std::uint64_t consumed = 0;
        int chunks = 0;
        for (const auto& range : expected["ranges"].toArray()) {
            const auto r = range.toArray();
            const auto begin = static_cast<std::uint64_t>(r[0].toInteger());
            const auto end = static_cast<std::uint64_t>(r[1].toInteger());
            check(begin == consumed && end > begin, "prewritten contiguous half-open chunk plan");
            auto values = field.readCells(begin, end - begin);
            exchangeBytes += values.size() * sizeof(Cell);
            check(values.size() == end - begin, "every chunk consumes its exact half-open range");
            ++chunks;
            for (std::size_t i = 0; i < values.size(); ++i) {
                const auto& cell = values[i];
                const auto raw = std::bit_cast<std::uint64_t>(cell.value);
                check(cell.c == begin + i && cell.cvId == cell.c &&
                          raw == bits(period[static_cast<int>((begin + i) % 24)]),
                      "every streamed value matches analytic periodic f8 rule and CV join");
                const auto formatted = widget.formatStored(cell.value, 2);
                check(formatted == textPeriod[static_cast<int>((begin + i) % 24)].toString() &&
                          std::bit_cast<std::uint64_t>(cell.value) == raw,
                      "every raw cell remains bit-identical after formatting");
            }
            const auto afterFormatting = field.readCells(begin, end - begin);
            exchangeBytes += afterFormatting.size() * sizeof(Cell);
            check(afterFormatting.size() == values.size(),
                  "formatting preserves stored chunk length");
            for (std::size_t i = 0; i < afterFormatting.size() && i < values.size(); ++i)
                check(std::bit_cast<std::uint64_t>(afterFormatting[i].value) ==
                          std::bit_cast<std::uint64_t>(values[i].value),
                      "re-read underlying stored f8 unchanged after formatting");
            consumed += values.size();
        }
        check(consumed == 1000000 && chunks == 16,
              "all one million cells and all 16 chunks executed");
        dies(field, expected["die_ids"].toArray());
    });
    check(executed == 44, "aggregate must execute all 44 required cases; no skips");
    std::cout << "executed=" << executed << " failed_assertions=" << failures << " skipped=0\n";
    QFile metrics(root + "/exchange.json");
    check(metrics.open(QIODevice::WriteOnly), "exchange metric output writable");
    metrics.write(QJsonDocument(QJsonObject{{"exchange_bytes", static_cast<qint64>(exchangeBytes)},
                                            {"executed_cases", executed},
                                            {"failed_assertions", failures}})
                      .toJson());
    return failures == 0 ? 0 : 1;
}
