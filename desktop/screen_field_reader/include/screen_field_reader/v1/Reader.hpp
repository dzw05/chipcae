#pragma once

#include <QJsonObject>
#include <QLabel>
#include <QString>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace screen_field_reader::v1 {
// Internal same-version seam; publication evidence is supplied by B.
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
struct FieldData;
class Field {
public:
    FieldBinding binding() const;
    std::vector<double> axis(std::size_t) const;
    std::vector<Cell> readCells(std::uint64_t, std::uint64_t) const;
    std::vector<Die> dies() const;
    std::uint64_t cellCount() const;
    Diagnostic diagnostic() const;
    QJsonObject summary() const;

private:
    explicit Field(std::shared_ptr<const FieldData> data) : data_(std::move(data)) {}
    std::shared_ptr<const FieldData> data_;
    friend class Reader;
};
struct OpenResult {
    std::shared_ptr<const Field> field;
    Diagnostic error;
};
class Reader {
public:
    OpenResult open(const PublishedResultContext&) const;
};
struct SelectionSnapshot {
    FieldBinding binding;
    QString dieId;
    std::uint64_t revision = 0;
    bool operator==(const SelectionSnapshot&) const = default;
};
class SelectionModel {
public:
    SelectionSnapshot snapshot() const { return selection_; }
    bool trySelect(const std::shared_ptr<const Field>&, const QString&);

private:
    SelectionSnapshot selection_;
};
// ReaderWidget invokes validate synchronously on its GUI thread. Implementations must
// return promptly without blocking IO or waiting for a worker/remote request. Refresh
// remote evidence on a worker beforehand; asynchronous validation is not implemented here.
// Calls are serialized on the GUI thread; shared worker state must be synchronized.
class LiveQueryPort {
public:
    virtual ~LiveQueryPort() = default;
    virtual Diagnostic validate(const FieldBinding&, const QString& sessionId) = 0;
    virtual void submit() = 0;
};
class ReaderWidget : public QLabel {
public:
    explicit ReaderWidget(SelectionModel&, LiveQueryPort&);
    void display(const OpenResult&, const QString&);
    bool queryActive(const QString&);
    bool storedAvailable() const;
    Diagnostic diagnostic() const { return error_; }
    QString formatStored(double, int) const;
    bool eligible() const { return false; }

private:
    SelectionModel& selection_;
    LiveQueryPort& live_;
    std::shared_ptr<const Field> field_;
    FieldBinding binding_;
    Diagnostic error_;
    void unavailable(Diagnostic);
};
} // namespace screen_field_reader::v1
