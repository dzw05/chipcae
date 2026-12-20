#pragma once

#include <QJsonObject>
#include <QLabel>
#include <QString>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace screen_field_reader::v1 {
// Internal same-version seam. Every body below is a TEST-FIRST compilation stub.
// No frozen wire keys or legacy interfaces are changed.
struct FieldBinding {
    QString resultId, attemptId, generation, nativeVersion;
    QString selectionMeshSig, nativeMeshSig, method, capabilityVersion;
    QString dieId, materialSide, readMethod;
    bool operator==(const FieldBinding&) const = default;
};
struct PublishedResultContext {
    QString directory;
    QJsonObject publication; // Injected B publication evidence, never inferred from attachments.
    QJsonObject previewSnapshot;
    QString confirmedPreviewSha256;
    FieldBinding expectedBinding;
};
struct Diagnostic {
    QString code, reason;
};
struct Cell {
    std::uint64_t i = 0, j = 0, k = 0, c = 0, cvId = 0;
    std::int64_t nativeRegionId = 0;
    double value = 0;
};
struct Die {
    QString id, materialSide, readMethod;
    std::int64_t nativeRegionId = 0;
    std::vector<std::uint64_t> cvIds;
    double powerW = 0, volumeM3 = 0;
};
class Field {
public:
    FieldBinding binding() const { return {}; }
    std::vector<double> axis(std::size_t) const { return {}; }
    std::vector<Cell> readCells(std::uint64_t, std::uint64_t) const { return {}; }
    std::vector<Die> dies() const { return {}; }
    std::uint64_t cellCount() const { return 0; }
};
struct OpenResult {
    std::shared_ptr<const Field> field;
    Diagnostic error;
};
class Reader {
public:
    OpenResult open(const PublishedResultContext&) const {
        return {nullptr,
                {QStringLiteral("UNIMPLEMENTED"),
                 QStringLiteral("N3 stored-field reader is not implemented")}};
    }
};
struct SelectionSnapshot {
    FieldBinding binding;
    QString dieId;
    std::uint64_t revision = 0;
    bool operator==(const SelectionSnapshot&) const = default;
};
class SelectionModel {
public:
    SelectionSnapshot snapshot() const { return {}; }
    bool trySelect(const std::shared_ptr<const Field>&, const QString&) { return false; }
};
class LiveQueryPort {
public:
    virtual ~LiveQueryPort() = default;
    virtual Diagnostic validate(const FieldBinding&, const QString& sessionId) = 0;
    virtual void submit() = 0;
};
class ReaderWidget : public QLabel {
public:
    explicit ReaderWidget(SelectionModel&, LiveQueryPort&) {}
    void display(const OpenResult&, const QString&) {}
    bool queryActive(const QString&) { return false; }
    bool storedAvailable() const { return false; }
    Diagnostic diagnostic() const { return {}; }
    QString formatStored(double, int) const { return {}; }
    bool eligible() const { return false; }
};
} // namespace screen_field_reader::v1
