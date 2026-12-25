#include "screen_field_reader/v1/Reader.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryFile>
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <hdf5.h>
#include <limits>
#include <map>
#include <set>
#include <sys/stat.h>

namespace screen_field_reader::v1 {
namespace {
struct Failure {
    Diagnostic error;
};
[[noreturn]] void fail(QString reason, QString code = "INTEGRITY_FAILED") {
    throw Failure{{std::move(code), std::move(reason)}};
}
struct Stamp {
    QString path, name;
    struct stat value{};
    bool unchanged() const {
        struct stat now{};
        if (::lstat(path.toUtf8().constData(), &now) != 0)
            return false;
#if defined(__APPLE__)
        const auto& modified = now.st_mtimespec;
        const auto& previousModified = value.st_mtimespec;
        const auto& changed = now.st_ctimespec;
        const auto& previousChanged = value.st_ctimespec;
#elif defined(__linux__)
        const auto& modified = now.st_mtim;
        const auto& previousModified = value.st_mtim;
        const auto& changed = now.st_ctim;
        const auto& previousChanged = value.st_ctim;
#else
#error "Reader source stamps require Apple or Linux nanosecond stat timestamps"
#endif
        return now.st_dev == value.st_dev && now.st_ino == value.st_ino &&
               now.st_size == value.st_size && now.st_nlink == 1 &&
               modified.tv_sec == previousModified.tv_sec &&
               modified.tv_nsec == previousModified.tv_nsec &&
               changed.tv_sec == previousChanged.tv_sec &&
               changed.tv_nsec == previousChanged.tv_nsec;
    }
};
// Parse the JSON grammar before Qt constructs objects, retaining duplicate-key evidence.
class JsonScan {
    QByteArray raw;
    qsizetype pos = 0;
    void ws() {
        while (pos < raw.size() &&
               (raw[pos] == ' ' || raw[pos] == '\n' || raw[pos] == '\r' || raw[pos] == '\t'))
            ++pos;
    }
    char peek() {
        ws();
        return pos < raw.size() ? raw[pos] : '\0';
    }
    QString string() {
        ws();
        auto start = pos++;
        while (pos < raw.size()) {
            char c = raw[pos++];
            if (c == '\\') {
                ++pos;
                continue;
            }
            if (c == '"') {
                auto doc = QJsonDocument::fromJson("[" + raw.mid(start, pos - start) + "]");
                if (doc.isNull())
                    fail("invalid JSON", "INPUT_INVALID");
                return doc.array()[0].toString();
            }
        }
        fail("invalid JSON", "INPUT_INVALID");
    }
    void value(int depth) {
        if (depth > 64)
            fail("JSON nesting limit", "INPUT_INVALID");
        char c = peek();
        if (c == '{' || c == '[') {
            ++pos;
            std::set<QString> keys;
            const char end = c == '{' ? '}' : ']';
            if (peek() == end) {
                ++pos;
                return;
            }
            for (;;) {
                if (c == '{') {
                    if (peek() != '"')
                        fail("invalid JSON", "INPUT_INVALID");
                    auto key = string();
                    if (!keys.insert(key).second)
                        fail("duplicate JSON key: " + key, "INPUT_INVALID");
                    if (peek() != ':')
                        fail("invalid JSON", "INPUT_INVALID");
                    ++pos;
                }
                value(depth + 1);
                char next = peek();
                ++pos;
                if (next == end)
                    return;
                if (next != ',')
                    fail("invalid JSON", "INPUT_INVALID");
            }
        }
        if (c == '"') {
            string();
            return;
        }
        auto start = pos;
        while (pos < raw.size() && raw[pos] != ',' && raw[pos] != ']' && raw[pos] != '}' &&
               raw[pos] != ' ' && raw[pos] != '\n' && raw[pos] != '\r')
            ++pos;
        if (start == pos)
            fail("invalid JSON", "INPUT_INVALID");
    }

public:
    explicit JsonScan(QByteArray bytes) : raw(std::move(bytes)) {}
    QJsonObject parse() {
        value(0);
        ws();
        QJsonParseError error;
        auto doc = QJsonDocument::fromJson(raw, &error);
        if (pos != raw.size() || error.error != QJsonParseError::NoError || !doc.isObject())
            fail("invalid JSON", "INPUT_INVALID");
        return doc.object();
    }
};
QByteArray canonical(const QJsonValue& v) {
    if (v.isObject()) {
        auto o = v.toObject();
        auto keys = o.keys();
        std::sort(keys.begin(), keys.end(), [](const QString& a, const QString& b) {
            return a.toUtf8() < b.toUtf8();
        });
        QByteArray out = "{";
        for (const auto& k : keys) {
            if (out.size() > 1)
                out += ',';
            out += canonical(k) + ":" + canonical(o[k]);
        }
        return out + "}";
    }
    if (v.isArray()) {
        QByteArray out = "[";
        for (const auto& x : v.toArray()) {
            if (out.size() > 1)
                out += ',';
            out += canonical(x);
        }
        return out + "]";
    }
    if (v.isDouble()) {
        double d = v.toDouble();
        if (!std::isfinite(d))
            fail("nonfinite preimage");
        if (d == 0)
            return "0";
        std::array<char, 128> buf{};
        auto r = std::to_chars(buf.data(), buf.data() + buf.size(), d, std::chars_format::general);
        QByteArray s(buf.data(), r.ptr - buf.data());
        auto e = s.indexOf('e');
        if (e < 0)
            return s;
        int exp = s.mid(e + 1).toInt();
        QByteArray m = s.left(e);
        bool neg = m.startsWith('-');
        if (neg)
            m.remove(0, 1);
        auto dot = m.indexOf('.');
        int decimal = dot < 0 ? m.size() : dot;
        m.replace(".", "");
        decimal += exp;
        if (std::abs(d) >= 1e-6 && std::abs(d) < 1e21) {
            if (decimal <= 0)
                m = "0." + QByteArray(-decimal, '0') + m;
            else if (decimal >= m.size())
                m += QByteArray(decimal - m.size(), '0');
            else
                m.insert(decimal, '.');
            return (neg ? "-" : "") + m;
        }
        return s.left(e) + "e" + (exp >= 0 ? "+" : "-") + QByteArray::number(std::abs(exp));
    }
    auto a = QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact);
    return a.mid(1, a.size() - 2);
}
QString hash(const QByteArray& b) {
    return QString::fromLatin1(QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex());
}
QString signature(const QString& kind, const QJsonValue& v) {
    return hash(canonical(QJsonArray{kind, "screen-c14n/1", v}));
}
void keys(const QJsonObject& object,
          std::initializer_list<const char*> allowed,
          const QString& path) {
    std::set<QString> names;
    for (auto key : allowed)
        names.insert(QString::fromLatin1(key));
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!names.contains(it.key()))
            fail("unknown " + path + " key: " + it.key(), "INPUT_INVALID");
}
void requireType(const QJsonObject& object, const char* key, QJsonValue::Type type) {
    if (object[key].type() != type)
        fail("invalid or missing field: " + QString(key), "INPUT_INVALID");
}
struct H {
    hid_t id;
    herr_t (*close)(hid_t);
    H(hid_t value, herr_t (*fn)(hid_t)) : id(value), close(fn) {
        if (id < 0)
            fail("invalid HDF attachment");
    }
    ~H() { close(id); }
    H(const H&) = delete;
    H& operator=(const H&) = delete;
};
struct Dataset {
    H ds, space;
    hsize_t size = 0;
    QString path;
    Dataset(hid_t file, QString p, bool floating)
        : ds(H5Dopen2(file, p.toUtf8(), H5P_DEFAULT), H5Dclose),
          space(H5Dget_space(ds.id), H5Sclose), path(std::move(p)) {
        H props(H5Dget_create_plist(ds.id), H5Pclose);
        if (H5Pget_external_count(props.id) > 0)
            fail("external dataset: " + path);
        if (H5Pget_layout(props.id) == H5D_VIRTUAL)
            fail("virtual dataset: " + path);
        H type(H5Dget_type(ds.id), H5Tclose);
        if (H5Tequal(type.id, floating ? H5T_IEEE_F64LE : H5T_STD_I64LE) <= 0) {
            if (H5Tget_order(type.id) != H5T_ORDER_LE && H5Tget_size(type.id) == 8)
                fail("invalid endian: " + path);
            fail("invalid dtype: " + path);
        }
        if (H5Sget_simple_extent_ndims(space.id) != 1)
            fail("invalid shape: " + path);
        H5Sget_simple_extent_dims(space.id, &size, nullptr);
    }
    template <class T>
    std::vector<T> read(hsize_t begin, hsize_t count) {
        if (begin > size || count > size - begin || count > 1048576)
            fail("invalid shape: " + path);
        std::vector<T> out(static_cast<std::size_t>(count));
        if (!count)
            return out;
        H mem(H5Screate_simple(1, &count, nullptr), H5Sclose);
        if (H5Sselect_hyperslab(space.id, H5S_SELECT_SET, &begin, nullptr, &count, nullptr) < 0 ||
            H5Dread(ds.id,
                    std::is_same_v<T, double> ? H5T_NATIVE_DOUBLE : H5T_NATIVE_INT64,
                    mem.id,
                    space.id,
                    H5P_DEFAULT,
                    out.data()) < 0)
            fail("truncated dataset: " + path);
        return out;
    }
    void expect(std::uint64_t n) {
        if (size != n)
            fail("invalid shape: " + path);
    }
};
QString attribute(hid_t object, const QString& name) {
    H attr(H5Aopen(object, name.toUtf8(), H5P_DEFAULT), H5Aclose);
    H type(H5Aget_type(attr.id), H5Tclose), space(H5Aget_space(attr.id), H5Sclose);
    if (H5Tget_class(type.id) != H5T_STRING || H5Sget_simple_extent_npoints(space.id) != 1)
        fail("invalid binding attribute: " + name);
    if (H5Tis_variable_str(type.id) > 0) {
        char* value = nullptr;
        if (H5Aread(attr.id, type.id, &value) < 0)
            fail("invalid binding attribute: " + name);
        QString result = QString::fromUtf8(value);
        H5free_memory(value);
        return result;
    }
    auto width = H5Tget_size(type.id);
    if (width > 4096)
        fail("oversized binding attribute");
    QByteArray bytes(static_cast<qsizetype>(width) + 1, '\0');
    if (H5Aread(attr.id, type.id, bytes.data()) < 0)
        fail("invalid binding attribute: " + name);
    return QString::fromUtf8(bytes.constData());
}
herr_t links(hid_t group, const char* name, const H5L_info_t* info, void* context) {
    auto& reason = *static_cast<QString*>(context);
    if (info->type != H5L_TYPE_HARD) {
        reason = "forbidden HDF link: /" + QString::fromUtf8(name);
        return 1;
    }
    H5O_info_t object{};
#if H5_VERSION_GE(1, 12, 0)
    const auto status = H5Oget_info_by_name(group, name, &object, H5O_INFO_BASIC, H5P_DEFAULT);
#else
    const auto status = H5Oget_info_by_name(group, name, &object, H5P_DEFAULT);
#endif
    if (status < 0 || object.rc > 1) {
        reason = "forbidden HDF alias";
        return 1;
    }
    if (object.type == H5O_TYPE_DATASET) {
        const auto ds = H5Dopen2(group, name, H5P_DEFAULT);
        const auto props = ds < 0 ? -1 : H5Dget_create_plist(ds);
        if (props < 0)
            reason = "invalid HDF dataset";
        else if (H5Pget_external_count(props) > 0)
            reason = "external dataset: /" + QString::fromUtf8(name);
        else if (H5Pget_layout(props) == H5D_VIRTUAL)
            reason = "virtual dataset: /" + QString::fromUtf8(name);
        if (props >= 0)
            H5Pclose(props);
        if (ds >= 0)
            H5Dclose(ds);
        if (!reason.isEmpty())
            return 1;
    }
    return 0;
}
void checkLinks(hid_t file) {
    QString reason;
    if (H5Lvisit(file, H5_INDEX_NAME, H5_ITER_NATIVE, links, &reason) < 0)
        fail("invalid HDF links");
    if (!reason.isEmpty())
        fail(reason);
}
} // namespace
struct FieldData {
    FieldBinding binding;
    std::array<std::vector<double>, 3> axes;
    std::vector<double> values;
    std::vector<std::int64_t> regions;
    std::vector<Die> dies;
    std::vector<Stamp> stamps;
    QJsonObject summary;
};
FieldBinding Field::binding() const {
    return data_->binding;
}
std::vector<double> Field::axis(std::size_t d) const {
    return d < 3 ? data_->axes[d] : std::vector<double>{};
}
std::vector<Die> Field::dies() const {
    return data_->dies;
}
std::uint64_t Field::cellCount() const {
    return data_->values.size();
}
QJsonObject Field::summary() const {
    return data_->summary;
}
Diagnostic Field::diagnostic() const {
    for (const auto& s : data_->stamps)
        if (!s.unchanged())
            return {"INTEGRITY_FAILED", "attachment replaced after open: " + s.name};
    return {};
}
std::vector<Cell> Field::readCells(std::uint64_t begin, std::uint64_t count) const {
    if (begin > cellCount() || count > cellCount() - begin || count > 1048576 ||
        !diagnostic().code.isEmpty())
        return {};
    std::vector<Cell> out;
    out.reserve(static_cast<std::size_t>(count));
    const auto nx = data_->axes[0].size() - 1, nz = data_->axes[2].size() - 1;
    for (auto c = begin; c < begin + count; ++c)
        out.push_back(
            {(c / nz) % nx, c / (nx * nz), c % nz, c, c, data_->regions[c], data_->values[c]});
    return out;
}
OpenResult Reader::open(const PublishedResultContext& ctx) const {
    try {
        auto data = std::make_shared<FieldData>();
        data->binding = ctx.expectedBinding;
        const auto pub = ctx.publication;
        if (pub["published"] != true || pub["result_id"].toString() != ctx.expectedBinding.resultId)
            fail("result identity differs from publication");
        const auto binding = pub["binding"].toObject();
        if (binding["preview_sha256"].toString() != ctx.confirmedPreviewSha256 ||
            signature("preview", ctx.previewSnapshot) != ctx.confirmedPreviewSha256)
            fail("preview digest differs from user confirmation");
        std::map<QString, std::unique_ptr<QTemporaryFile>> snapshots;
        std::set<QString> names;
        for (const auto& item : pub["files"].toArray()) {
            auto f = item.toObject();
            auto name = f["name"].toString(), rel = f["path"].toString();
            if (rel != name || !rel.startsWith("artifacts/") || rel.contains("..") ||
                rel.contains('\\') || rel.count('/') != 1)
                fail("unsafe attachment path: " + rel);
            if (!names.insert(name).second)
                fail("duplicate attachment name: " + name);
            if (name != "artifacts/audit.h5" && name != "artifacts/field.vtkhdf" &&
                name != "artifacts/model.json")
                fail("unknown attachment: " + name);
            auto parent = std::filesystem::path((ctx.directory + "/artifacts").toStdString());
            if (std::filesystem::is_symlink(parent))
                fail("forbidden symbolic link: " + name);
            Stamp stamp{ctx.directory + "/" + rel, name, {}};
            if (::lstat(stamp.path.toUtf8().constData(), &stamp.value) != 0)
                fail("missing attachment: " + name);
            if (S_ISLNK(stamp.value.st_mode))
                fail("forbidden symbolic link: " + name);
            if (!S_ISREG(stamp.value.st_mode) || stamp.value.st_nlink != 1)
                fail("forbidden hard link alias: " + name);
            QFile source(stamp.path);
            if (!source.open(QIODevice::ReadOnly))
                fail("missing attachment: " + name);
            if (source.size() < f["bytes"].toInteger())
                fail("truncated attachment: " + name);
            auto snapshot = std::make_unique<QTemporaryFile>(ctx.directory + "/.reader-XXXXXX");
            if (!snapshot->open())
                fail("cannot create attachment snapshot");
            QCryptographicHash digest(QCryptographicHash::Sha256);
            while (!source.atEnd()) {
                auto bytes = source.read(1048576);
                if (bytes.isEmpty() && source.error() != QFileDevice::NoError)
                    fail("attachment read failed: " + name);
                digest.addData(bytes);
                if (snapshot->write(bytes) != bytes.size())
                    fail("attachment snapshot write failed");
            }
            snapshot->flush();
            if (source.size() != f["bytes"].toInteger() ||
                QString::fromLatin1(digest.result().toHex()) != f["sha256"].toString())
                fail("attachment digest mismatch: " + name);
            if (!stamp.unchanged())
                fail("attachment replaced after open: " + name);
            data->stamps.push_back(stamp);
            snapshots.emplace(name, std::move(snapshot));
        }
        if (snapshots.size() != 3)
            fail("missing required attachments");
        auto& modelFile = *snapshots.at("artifacts/model.json");
        modelFile.seek(0);
        if (modelFile.size() > 16777216)
            fail("model JSON size limit");
        auto model = JsonScan(modelFile.readAll()).parse();
        const std::set<QString> modelKeys{"schema", "binding", "selection", "native", "definition"};
        for (auto it = model.begin(); it != model.end(); ++it)
            if (!modelKeys.contains(it.key()))
                fail("unknown model key: " + it.key(), "INPUT_INVALID");
        if (model["schema"] != "screen-model/1")
            fail("unsupported schema: " + model["schema"].toString(), "UNSUPPORTED");
        auto mb = model["binding"].toObject();
        for (const auto& key : {"attempt_id",
                                "generation",
                                "native_version",
                                "selection_mesh_sig",
                                "native_mesh_sig",
                                "method",
                                "capability_version",
                                "process_instance",
                                "input_hash",
                                "model_id",
                                "model_hash",
                                "preview_sha256",
                                "checker_lock_sha256"}) {
            if (!mb.contains(key))
                fail("missing required field: binding." + QString(key), "INPUT_INVALID");
            if (!mb[key].isString())
                fail("binding." + QString(key) + " must be a string", "INPUT_INVALID");
            if (mb[key] != binding[key])
                fail("attachment binding differs from publication: " + QString(key));
        }
        const auto& b = ctx.expectedBinding;
        for (const auto& pair :
             std::vector<std::pair<QString, QString>>{{"attempt_id", b.attemptId},
                                                      {"generation", b.generation},
                                                      {"native_version", b.nativeVersion},
                                                      {"selection_mesh_sig", b.selectionMeshSig},
                                                      {"native_mesh_sig", b.nativeMeshSig},
                                                      {"method", b.method},
                                                      {"capability_version", b.capabilityVersion}})
            if (binding[pair.first].toString() != pair.second)
                fail("trusted binding mismatch: " + pair.first);
        if (signature("selection", model["selection"]) != b.selectionMeshSig)
            fail("selection signature preimage mismatch");
        if (signature("native", model["native"]) != b.nativeMeshSig)
            fail("native signature preimage mismatch");
        if (signature("model", model["definition"]) != binding["model_hash"].toString())
            fail("model signature preimage mismatch");
        const auto definition = model["definition"].toObject();
        if (definition["selection_mesh_sig"] != b.selectionMeshSig ||
            definition["native_mesh_sig"] != b.nativeMeshSig)
            fail("definition mesh binding mismatch");
        if (model["selection"] != ctx.previewSnapshot["selection"])
            fail("selection differs from confirmed preview");
        keys(mb,
             {"attempt_id",
              "generation",
              "native_version",
              "selection_mesh_sig",
              "native_mesh_sig",
              "method",
              "capability_version",
              "process_instance",
              "input_hash",
              "model_id",
              "model_hash",
              "preview_sha256",
              "checker_lock_sha256"},
             "binding");
        const auto selection = model["selection"].toObject();
        keys(selection,
             {"method",
              "axes_m",
              "partitions",
              "refinements",
              "method_version",
              "selection_constraints",
              "settings"},
             "selection");
        keys(model["native"].toObject(),
             {"method", "method_version", "settings", "regions", "arrays"},
             "native");
        keys(model["definition"].toObject(),
             {"read_method", "temperature_kind", "selection_mesh_sig", "native_mesh_sig"},
             "definition");
        keys(selection["axes_m"].toObject(), {"x", "y", "z"}, "axes");
        keys(selection["selection_constraints"].toObject(),
             {"resolution_mode"},
             "selection constraints");
        keys(selection["settings"].toObject(),
             {"solver", "pc", "tolerances", "iteration_limit", "transfer", "process"},
             "selection settings");
        keys(selection["settings"].toObject()["process"].toObject(),
             {"ranks", "threads"},
             "process");
        if (b.method != "cc_struct_tpfa/1")
            fail("unsupported method: " + b.method, "UNSUPPORTED");
        if (model["definition"].toObject()["read_method"] != "cv-cell/1" ||
            b.readMethod != "cv-cell/1")
            fail("unsupported read_method: " + b.readMethod, "UNSUPPORTED");
        for (auto name : {"selection", "native", "definition"})
            requireType(model, name, QJsonValue::Object);
        data->summary = pub["summary"].toObject();
        if (!data->summary["temperature_kind"].isString() || !data->summary["ambient_C"].isDouble())
            fail("stored temperature reference is missing", "REFERENCE_MISSING");
        if (data->summary["temperature_kind"] != "stored_C")
            fail("absolute_K leaked into stored Celsius summary");
        for (const auto& key : {"peak_C", "mean_C", "peak_rise_ambient_K", "ambient_C"})
            if (!data->summary[key].isDouble() || !std::isfinite(data->summary[key].toDouble()))
                fail("invalid stored summary");
        auto native = model["native"].toObject();
        std::set<QString> dieIds;
        std::map<std::int64_t, std::size_t> owners;
        for (const auto& value : pub["dies"].toArray()) {
            auto d = value.toObject();
            keys(d,
                 {"die_id", "native_region_id", "material_side", "read_method", "power_W"},
                 "die");
            requireType(d, "die_id", QJsonValue::String);
            requireType(d, "native_region_id", QJsonValue::Double);
            requireType(d, "material_side", QJsonValue::String);
            requireType(d, "read_method", QJsonValue::String);
            requireType(d, "power_W", QJsonValue::Double);
            if (d["native_region_id"].toDouble() !=
                static_cast<double>(d["native_region_id"].toInteger()))
                fail("invalid native_region_id");
            Die die;
            die.id = d["die_id"].toString();
            die.materialSide = d["material_side"].toString();
            die.readMethod = d["read_method"].toString();
            die.nativeRegionId = d["native_region_id"].toInteger();
            die.powerW = d["power_W"].toDouble();
            if (die.id.isEmpty() || !std::isfinite(die.powerW) || die.powerW < 0)
                fail("invalid die");
            if (!dieIds.insert(die.id).second)
                fail("duplicate die_id: " + die.id);
            if (!owners.emplace(die.nativeRegionId, data->dies.size()).second)
                fail("ambiguous die ownership", "IDENTITY_AMBIGUOUS");
            if (die.readMethod != "cv-cell/1")
                fail("unsupported read_method: " + die.readMethod, "UNSUPPORTED");
            bool matched = false;
            for (const auto& region : native["regions"].toArray()) {
                auto r = region.toObject();
                if (r["die_id"] == die.id &&
                    r["native_region_id"].toInteger() == die.nativeRegionId)
                    matched = r["material_side"] == die.materialSide;
            }
            if (!matched)
                fail("material side mismatch: " + die.id);
            data->dies.push_back(std::move(die));
        }
        if (data->dies.empty())
            fail("missing dies");
        auto selected = std::find_if(data->dies.begin(), data->dies.end(), [&](const Die& die) {
            return die.id == b.dieId && die.materialSide == b.materialSide &&
                   die.readMethod == b.readMethod;
        });
        if (selected == data->dies.end())
            fail("trusted die binding mismatch");
        H audit(H5Fopen(snapshots.at("artifacts/audit.h5")->fileName().toUtf8(),
                        H5F_ACC_RDONLY,
                        H5P_DEFAULT),
                H5Fclose);
        H field(H5Fopen(snapshots.at("artifacts/field.vtkhdf")->fileName().toUtf8(),
                        H5F_ACC_RDONLY,
                        H5P_DEFAULT),
                H5Fclose);
        checkLinks(audit.id);
        checkLinks(field.id);
        H fieldGroup(H5Gopen2(field.id, "/VTKHDF", H5P_DEFAULT), H5Gclose);
        if (attribute(audit.id, "schema") != "screen-audit/1")
            fail("unsupported audit schema", "UNSUPPORTED");
        for (auto it = mb.begin(); it != mb.end(); ++it)
            if (attribute(audit.id, it.key()) != it.value().toString() ||
                attribute(fieldGroup.id, it.key()) != it.value().toString())
                fail("HDF binding mismatch: " + it.key());
        std::array<hsize_t, 3> lengths{};
        for (int d = 0; d < 3; ++d) {
            Dataset axis(audit.id, "/struct/" + QString("xyz"[d]) + "_m", true);
            lengths[d] = axis.size;
        }
        std::uint64_t count = 1;
        for (auto length : lengths) {
            if (length < 2 || count > std::numeric_limits<std::uint64_t>::max() / (length - 1))
                fail("cell count product overflow");
            count *= length - 1;
        }
        if (count > 10000000)
            fail("cell count exceeds reader limit");
        auto previewAxes = ctx.previewSnapshot["selection"].toObject()["axes_m"].toObject();
        for (int d = 0; d < 3; ++d) {
            QString path = "/struct/" + QString("xyz"[d]) + "_m";
            Dataset axis(audit.id, path, true);
            auto& values = data->axes[d];
            for (hsize_t begin = 0; begin < axis.size; begin += 65536) {
                auto chunk = axis.read<double>(begin, std::min<hsize_t>(65536, axis.size - begin));
                values.insert(values.end(), chunk.begin(), chunk.end());
            }
            for (std::size_t i = 0; i < values.size(); ++i)
                if (!std::isfinite(values[i]) || (i > 0 && values[i] <= values[i - 1]))
                    fail("axis must be strictly increasing: " + path);
            auto expected = previewAxes[QString("xyz"[d])].toArray();
            if (static_cast<std::size_t>(expected.size()) != values.size())
                fail("actual axes differ from confirmed preview");
            for (std::size_t i = 0; i < values.size(); ++i)
                if (std::bit_cast<std::uint64_t>(values[i]) !=
                    std::bit_cast<std::uint64_t>(expected[static_cast<qsizetype>(i)].toDouble()))
                    fail("actual axes differ from confirmed preview");
            QByteArray raw(reinterpret_cast<const char*>(values.data()),
                           static_cast<qsizetype>(values.size() * 8));
            bool matched = false;
            for (auto a : native["arrays"].toArray()) {
                auto o = a.toObject();
                if (o["path"] == path)
                    matched = o["sha256"].toString() == hash(raw);
            }
            if (!matched)
                fail("native axis digest mismatch");
        }
        Dataset temp(audit.id, "/cv/T_cell_K", true), volume(audit.id, "/cv/volume_m3", true),
            region(audit.id, "/cv/native_region_id", false), dof(audit.id, "/struct/cv_dof", false),
            inverse(audit.id, "/struct/dof_cv", false);
        Dataset ids(field.id, "/VTKHDF/CellData/cv_id", false),
            ft(field.id, "/VTKHDF/CellData/T_cell_K", true),
            fr(field.id, "/VTKHDF/CellData/native_region_id", false),
            fv(field.id, "/VTKHDF/CellData/volume_m3", true);
        for (auto* ds : {&temp, &volume, &region, &dof, &inverse, &ids, &ft, &fr, &fv})
            ds->expect(count);
        data->values.resize(count);
        data->regions.resize(count);
        std::vector<double> volumes(count);
        std::vector<bool> seen(count, false);
        // Establish the complete unique key set before joining any dependent values.
        for (std::uint64_t begin = 0; begin < count; begin += 65536) {
            auto chunk =
                ids.read<std::int64_t>(begin, std::min<std::uint64_t>(65536, count - begin));
            for (auto id : chunk) {
                if (id < 0 || static_cast<std::uint64_t>(id) >= count)
                    fail("missing cv_id reference");
                auto c = static_cast<std::size_t>(id);
                if (seen[c])
                    fail("duplicate cv_id reference");
                seen[c] = true;
            }
        }

        for (std::uint64_t begin = 0; begin < count; begin += 65536) {
            auto n = std::min<std::uint64_t>(65536, count - begin);
            auto t = temp.read<double>(begin, n), v = volume.read<double>(begin, n);
            auto r = region.read<std::int64_t>(begin, n);
            auto dd = dof.read<std::int64_t>(begin, n), ii = inverse.read<std::int64_t>(begin, n);
            for (std::size_t i = 0; i < n; ++i) {
                if (!std::isfinite(t[i]))
                    fail("nonfinite value: /cv/T_cell_K");
                if (!std::isfinite(v[i]) || v[i] <= 0)
                    fail("nonpositive volume: /cv/volume_m3");
                if (dd[i] != static_cast<std::int64_t>(begin + i) || ii[i] != dd[i])
                    fail("invalid CV/DOF mapping");
                auto owner = owners.find(r[i]);
                if (owner == owners.end())
                    fail("missing native_region_id reference");
                auto& die = data->dies[owner->second];
                die.cvIds.push_back(begin + i);
                die.volumeM3 += v[i];
                if (!std::isfinite(die.volumeM3))
                    fail("volume overflow");
                data->values[begin + i] = t[i];
                data->regions[begin + i] = r[i];
                volumes[begin + i] = v[i];
            }
        }
        for (std::uint64_t begin = 0; begin < count; begin += 65536) {
            auto n = std::min<std::uint64_t>(65536, count - begin);
            auto cv = ids.read<std::int64_t>(begin, n), r = fr.read<std::int64_t>(begin, n);
            auto t = ft.read<double>(begin, n), v = fv.read<double>(begin, n);
            for (std::size_t i = 0; i < n; ++i) {
                auto c = static_cast<std::size_t>(cv[i]);
                if (!owners.contains(r[i]))
                    fail("missing native_region_id reference");
                if (r[i] != data->regions[c] ||
                    std::bit_cast<std::uint64_t>(t[i]) !=
                        std::bit_cast<std::uint64_t>(data->values[c]) ||
                    std::bit_cast<std::uint64_t>(v[i]) != std::bit_cast<std::uint64_t>(volumes[c]))
                    fail("field CV join mismatch");
            }
        }
        const std::uint64_t points = lengths[0] * lengths[1] * lengths[2];
        Dataset np(field.id, "/VTKHDF/NumberOfPoints", false),
            nc(field.id, "/VTKHDF/NumberOfCells", false),
            ni(field.id, "/VTKHDF/NumberOfConnectivityIds", false);
        np.expect(1);
        nc.expect(1);
        ni.expect(1);
        if (np.read<std::int64_t>(0, 1)[0] != static_cast<std::int64_t>(points) ||
            nc.read<std::int64_t>(0, 1)[0] != static_cast<std::int64_t>(count) ||
            ni.read<std::int64_t>(0, 1)[0] != static_cast<std::int64_t>(count * 8))
            fail("VTK geometry count mismatch");
        H pointData(H5Dopen2(field.id, "/VTKHDF/Points", H5P_DEFAULT), H5Dclose);
        H pointType(H5Dget_type(pointData.id), H5Tclose),
            pointSpace(H5Dget_space(pointData.id), H5Sclose);
        hsize_t pointShape[2]{};
        if (H5Tequal(pointType.id, H5T_IEEE_F64LE) <= 0 ||
            H5Sget_simple_extent_ndims(pointSpace.id) != 2)
            fail("invalid VTK points");
        H5Sget_simple_extent_dims(pointSpace.id, pointShape, nullptr);
        if (pointShape[0] != points || pointShape[1] != 3)
            fail("invalid VTK point shape");
        for (hsize_t begin = 0; begin < points; begin += 65536) {
            hsize_t size = std::min<hsize_t>(65536, points - begin), start[2]{begin, 0},
                    shape[2]{size, 3};
            H memory(H5Screate_simple(2, shape, nullptr), H5Sclose);
            std::vector<double> values(static_cast<std::size_t>(size * 3));
            if (H5Sselect_hyperslab(pointSpace.id, H5S_SELECT_SET, start, nullptr, shape, nullptr) <
                    0 ||
                H5Dread(pointData.id,
                        H5T_NATIVE_DOUBLE,
                        memory.id,
                        pointSpace.id,
                        H5P_DEFAULT,
                        values.data()) < 0)
                fail("invalid VTK points");
            for (hsize_t i = 0; i < size; ++i) {
                auto p = begin + i;
                std::array<std::uint64_t, 3> coordinate{
                    (p / lengths[2]) % lengths[0], p / (lengths[0] * lengths[2]), p % lengths[2]};
                for (std::size_t d = 0; d < 3; ++d)
                    if (std::bit_cast<std::uint64_t>(values[i * 3 + d]) !=
                        std::bit_cast<std::uint64_t>(data->axes[d][coordinate[d]]))
                        fail("VTK points differ from actual axes");
            }
        }
        H types(H5Dopen2(field.id, "/VTKHDF/Types", H5P_DEFAULT), H5Dclose);
        H typeType(H5Dget_type(types.id), H5Tclose), typeSpace(H5Dget_space(types.id), H5Sclose);
        hsize_t typeCount = 0;
        if (H5Tequal(typeType.id, H5T_STD_U8LE) <= 0 ||
            H5Sget_simple_extent_ndims(typeSpace.id) != 1)
            fail("invalid VTK cell types");
        H5Sget_simple_extent_dims(typeSpace.id, &typeCount, nullptr);
        if (typeCount != count)
            fail("invalid VTK cell type shape");
        for (hsize_t begin = 0; begin < count; begin += 65536) {
            hsize_t size = std::min<hsize_t>(65536, count - begin);
            H memory(H5Screate_simple(1, &size, nullptr), H5Sclose);
            std::vector<unsigned char> values(static_cast<std::size_t>(size));
            if (H5Sselect_hyperslab(typeSpace.id, H5S_SELECT_SET, &begin, nullptr, &size, nullptr) <
                    0 ||
                H5Dread(types.id,
                        H5T_NATIVE_UCHAR,
                        memory.id,
                        typeSpace.id,
                        H5P_DEFAULT,
                        values.data()) < 0)
                fail("invalid VTK cell types");
            for (auto value : values)
                if (value != 12)
                    fail("unsupported VTK cell type", "UNSUPPORTED");
        }
        Dataset offsets(field.id, "/VTKHDF/Offsets", false),
            connectivity(field.id, "/VTKHDF/Connectivity", false);
        offsets.expect(count + 1);
        connectivity.expect(count * 8);
        for (std::uint64_t begin = 0; begin < count + 1; begin += 65536) {
            auto chunk = offsets.read<std::int64_t>(
                begin, std::min<std::uint64_t>(65536, count + 1 - begin));
            for (std::size_t i = 0; i < chunk.size(); ++i)
                if (chunk[i] != static_cast<std::int64_t>((begin + i) * 8))
                    fail("invalid VTK offset");
        }
        for (std::uint64_t begin = 0; begin < count; begin += 8192) {
            const auto n = std::min<std::uint64_t>(8192, count - begin);
            const auto cv = ids.read<std::int64_t>(begin, n);
            const auto chunk = connectivity.read<std::int64_t>(begin * 8, n * 8);
            const auto nx = lengths[0] - 1, nz = lengths[2] - 1;
            const auto dx = lengths[2], dy = lengths[0] * lengths[2];
            for (std::size_t row = 0; row < n; ++row) {
                const auto c = static_cast<std::uint64_t>(cv[row]);
                const auto i = (c / nz) % nx, j = c / (nx * nz), k = c % nz;
                const auto base = (j * lengths[0] + i) * lengths[2] + k;
                const std::array<std::uint64_t, 8> expected{base,
                                                            base + dx,
                                                            base + dx + dy,
                                                            base + dy,
                                                            base + 1,
                                                            base + dx + 1,
                                                            base + dx + dy + 1,
                                                            base + dy + 1};
                for (std::size_t vertex = 0; vertex < expected.size(); ++vertex) {
                    const auto reference = chunk[row * 8 + vertex];
                    if (reference < 0 || static_cast<std::uint64_t>(reference) >= points)
                        fail("invalid VTK point reference");
                    if (static_cast<std::uint64_t>(reference) != expected[vertex])
                        fail("VTK connectivity differs from cv_id geometry");
                }
            }
        }
        for (const auto& die : data->dies)
            if (die.cvIds.empty())
                fail("missing die geometry");
        for (const auto& stamp : data->stamps)
            if (!stamp.unchanged())
                fail("attachment replaced after open: " + stamp.name);
        return {std::shared_ptr<const Field>(new Field(std::move(data))), {}};
    } catch (const Failure& e) {
        return {nullptr, e.error};
    } catch (const std::exception& e) {
        return {nullptr, {"INTEGRITY_FAILED", QString::fromUtf8(e.what())}};
    }
}
} // namespace screen_field_reader::v1
