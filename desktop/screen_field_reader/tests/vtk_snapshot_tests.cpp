#include "../src/ValidatedVtk.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <iostream>
#include <stdexcept>
#include <vtkDataObject.h>

using namespace screen_field_reader::v1;
namespace {
QJsonObject json(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("missing synthetic input");
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject())
        throw std::runtime_error("invalid synthetic input");
    return doc.object();
}
PublishedResultContext context(const QString& dir) {
    const auto trusted = json(dir + "/trusted.json");
    const auto b = trusted["binding"].toObject();
    return {dir,
            json(dir + "/publication.json"),
            json(dir + "/preview.json"),
            trusted["confirmed_preview_sha256"].toString(),
            {b["result_id"].toString(),
             b["attempt_id"].toString(),
             b["generation"].toString(),
             b["native_version"].toString(),
             b["selection_mesh_sig"].toString(),
             b["native_mesh_sig"].toString(),
             b["method"].toString(),
             b["capability_version"].toString(),
             b["die_id"].toString(),
             b["material_side"].toString(),
             b["read_method"].toString()}};
}
void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
void replace(PublishedResultContext& caller, bool changeBytes) {
    const QString path = caller.directory + "/artifacts/field.vtkhdf";
    QFile original(path);
    require(original.open(QIODevice::ReadOnly), "open original");
    auto bytes = original.readAll();
    original.close();
    if (changeBytes)
        bytes.append("replacement after validation");
    QFile replacement(path + ".replacement");
    require(replacement.open(QIODevice::WriteOnly), "create replacement");
    require(replacement.write(bytes) == bytes.size(), "write replacement");
    replacement.close();
    require(QFile::rename(path, path + ".original"), "retain original inode");
    require(replacement.rename(path), "replace source inode");
    auto files = caller.publication["files"].toArray();
    for (qsizetype i = 0; i < files.size(); ++i) {
        auto entry = files[i].toObject();
        if (entry["name"] != "artifacts/field.vtkhdf")
            continue;
        entry["sha256"] = QString::fromLatin1(
            QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        entry["bytes"] = static_cast<qint64>(bytes.size());
        files[i] = entry;
    }
    caller.publication["files"] = files;
}
} // namespace
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (argc != 2)
        return 2;
    const QString root = QString::fromLocal8Bit(argv[1]);
    try {
        auto caller = context(root + "/unchanged");
        require(loadStoredVtk(caller).object != nullptr, "valid single-link VTK must load");
        std::cout << "CASE unchanged PASS\n";
        const detail::ValidatedVtk frozen(caller);
        caller.directory = root + "/nonexistent";
        caller.publication = {};
        caller.expectedBinding = {};
        require(frozen.load().object != nullptr, "caller mutation must not change frozen evidence");
        std::cout << "CASE caller_mutation PASS\n";
        for (const bool changeBytes : {false, true}) {
            auto changed = context(root + (changeBytes ? "/changed" : "/identical"));
            const detail::ValidatedVtk validated(changed);
            replace(changed, changeBytes);
            const auto result = validated.load();
            require(result.object == nullptr, "replacement must be rejected");
            require(result.error.code == "INTEGRITY_FAILED", "replacement diagnostic code");
            require(result.error.reason ==
                        (changeBytes ? "VTK snapshot digest mismatch"
                                     : "attachment replaced after open: artifacts/field.vtkhdf"),
                    "replacement must fail at frozen digest or original source stamp");
            std::cout << "CASE " << (changeBytes ? "changed" : "identical") << " PASS\n";
        }
        std::cout << "executed=4 failed_assertions=0 skipped=0\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "ASSERTION FAILED: " << error.what() << '\n';
        return 1;
    }
}
