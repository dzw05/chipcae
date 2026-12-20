#include "screen_field_reader/v1/ResultSessionAdapter.hpp"

#include "ResultSession.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryFile>
#include <vtkDataObject.h>

namespace screen_field_reader::v1 {
VtkResult loadStoredVtk(const PublishedResultContext& context) {
    auto validated = Reader{}.open(context);
    if (!validated.field)
        return {nullptr, validated.error};
    // Give legacy IO an isolated immutable snapshot rather than the caller's mutable path.
    QTemporaryFile snapshot(context.directory + "/.reader-vtk-XXXXXX.vtkhdf");
    if (!snapshot.open())
        return {nullptr, {"INTEGRITY_FAILED", "cannot create VTK snapshot"}};
    QFile source(context.directory + "/artifacts/field.vtkhdf");
    if (!source.open(QIODevice::ReadOnly))
        return {nullptr, {"INTEGRITY_FAILED", "cannot open VTK attachment"}};
    QCryptographicHash digest(QCryptographicHash::Sha256);
    while (!source.atEnd()) {
        const auto chunk = source.read(1048576);
        if (chunk.isEmpty() && source.error() != QFileDevice::NoError)
            return {nullptr, {"INTEGRITY_FAILED", "VTK snapshot read failed"}};
        digest.addData(chunk);
        if (snapshot.write(chunk) != chunk.size())
            return {nullptr, {"INTEGRITY_FAILED", "VTK snapshot write failed"}};
    }
    if (!snapshot.flush())
        return {nullptr, {"INTEGRITY_FAILED", "VTK snapshot flush failed"}};
    QString expected;
    for (const auto& value : context.publication["files"].toArray()) {
        auto file = value.toObject();
        if (file["name"] == "artifacts/field.vtkhdf")
            expected = file["sha256"].toString();
    }
    if (QString::fromLatin1(digest.result().toHex()) != expected)
        return {nullptr, {"INTEGRITY_FAILED", "VTK snapshot digest mismatch"}};
    if (auto error = validated.field->diagnostic(); !error.code.isEmpty())
        return {nullptr, error};
    chipcae::desktop::ResultSession session;
    if (!session.open(snapshot.fileName()))
        return {nullptr, {"INTEGRITY_FAILED", session.error()}};
    auto object = session.loadStep(0, "T_cell_K");
    if (!object)
        return {nullptr, {"INTEGRITY_FAILED", session.error()}};
    if (auto error = validated.field->diagnostic(); !error.code.isEmpty())
        return {nullptr, error};
    return {object, {}};
}
} // namespace screen_field_reader::v1
