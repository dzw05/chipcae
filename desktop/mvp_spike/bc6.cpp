#include "bc6.hpp"

#include <QJsonArray>
#include <QStringList>
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace spike {
namespace {
void need(bool ok, const char* why) {
    if (!ok)
        throw std::invalid_argument(why);
}
// 桌面封套扫描器；不求解、不重采样、不补源 ID。前缀约束对应
// 9f98df84 product.cpp:265-283；固定行段对应 12-26 09:05 定稿。
class Cursor {
    std::string_view bytes;
    std::size_t pos = 0;

public:
    explicit Cursor(std::string_view input) : bytes(input) {}
    std::string_view rest() const { return bytes.substr(pos); }
    bool eof() {
        while (pos < bytes.size() && std::isspace(static_cast<unsigned char>(bytes[pos])))
            ++pos;
        return pos == bytes.size();
    }
    std::string_view token() {
        need(!eof(), "unexpected EOF");
        auto begin = pos;
        while (pos < bytes.size() && !std::isspace(static_cast<unsigned char>(bytes[pos])))
            ++pos;
        need(pos - begin <= 96, "oversized token");
        return bytes.substr(begin, pos - begin);
    }
    template <class T>
    T number() {
        auto s = token();
        T value{};
        auto r = std::from_chars(s.data(), s.data() + s.size(), value);
        need(r.ec == std::errc{} && r.ptr == s.data() + s.size() && std::isfinite(value),
             "invalid number");
        return value;
    }
    std::size_t count() { return number<std::size_t>(); }
    void end() { need(eof(), "extra line fields"); }
    std::string_view line() {
        need(pos < bytes.size(), "missing segment line");
        const auto begin = pos;
        auto end = bytes.find('\n', pos);
        pos = end == std::string_view::npos ? bytes.size() : end + 1;
        return bytes.substr(begin, (end == std::string_view::npos ? bytes.size() : end) - begin);
    }
};
const std::array<const char*, 6> names{"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"};
QString text(std::string_view s) {
    return QString::fromUtf8(s.data(), qsizetype(s.size()));
}
std::string id(Cursor& c) {
    auto s = c.token();
    for (unsigned char ch : s)
        need(std::isalnum(ch) || ch == '_' || ch == '-' || ch == '.', "invalid ID");
    return std::string(s);
}
struct Face {
    std::string kind;
    std::vector<double> parameters;
    bool operator==(const Face&) const = default;
    QJsonObject json(int face) const {
        QJsonArray p;
        for (double x : parameters)
            p.append(x);
        return {{"face", names[std::size_t(face)]}, {"kind", text(kind)}, {"parameters", p}};
    }
    QString label() const {
        QStringList list{text(kind)};
        for (double x : parameters)
            list.append(QString::number(x, 'g', 17));
        return list.join(' ');
    }
};
struct Source {
    std::string host, kind, face;
    double watts;
    bool identity(const Source& other) const {
        return host == other.host && kind == other.kind && face == other.face;
    }
    QJsonObject json(const std::string& source) const {
        return {{"source_id", text(source)},
                {"host_die_id", text(host)},
                {"kind", text(kind)},
                {"face", text(face)},
                {"power_W", watts}};
    }
};
struct Field {
    bool segment = false;
    double power = 0;
    std::array<Face, 6> faces;
    std::map<std::string, Source> sources;
    QJsonObject json() const {
        QJsonArray f, s;
        if (segment)
            for (int i = 0; i < 6; ++i)
                f.append(faces[std::size_t(i)].json(i));
        for (const auto& [key, source] : sources)
            s.append(source.json(key));
        return {{"has_bc6", segment}, {"power_W", power}, {"faces", f}, {"sources", s}};
    }
};
Field decode(std::string_view bytes) {
    // 沿用 product.cpp:17 的结果字节上限；comparison 的 8 MiB 门不变。
    need(bytes.size() <= 512ULL * 1024 * 1024, "field too large");
    Cursor in(bytes);
    need(in.token() == "cc_struct_tpfa/1-K-v2", "expected 1-K-v2 field");
    std::array<std::size_t, 3> size{};
    std::size_t cells = 1;
    for (auto& n : size) {
        n = in.count();
        need(n > 0 && n <= bytes.size() / 2 && cells <= bytes.size() / 2 / n, "invalid grid");
        cells *= n;
    }
    for (auto n : size) {
        double first = in.number<double>(), previous = first;
        for (std::size_t i = 0; i < n; ++i) {
            auto next = in.number<double>();
            need(next > previous, "invalid axis");
            previous = next;
        }
        need(std::isfinite(previous - first), "axis overflow");
    }
    std::array<double, 3> triple{};
    for (auto& x : triple)
        x = in.number<double>();
    const bool zero = triple == std::array<double, 3>{0, 0, 0};
    need(zero || std::all_of(triple.begin(), triple.end(), [](double x) { return x > 0; }),
         "invalid legacy boundary");
    Field field;
    field.power = in.number<double>();
    auto directions = in.count();
    need(field.power >= 0 && directions <= cells, "invalid total or directions");
    auto dies = in.count();
    need(dies > 0 && dies <= 4096 && dies <= cells, "invalid die count");
    struct Box {
        std::array<std::size_t, 3> lo, hi;
    };
    std::map<std::string, Box> hosts;
    auto remainingCells = cells;
    for (std::size_t i = 0; i < dies; ++i) {
        auto key = id(in);
        Box box;
        for (auto& x : box.lo)
            x = in.count();
        for (auto& x : box.hi)
            x = in.count();
        std::size_t volume = 1;
        for (int d = 0; d < 3; ++d) {
            need(box.lo[d] < box.hi[d] && box.hi[d] <= size[d], "invalid die box");
            volume *= box.hi[d] - box.lo[d];
        }
        auto report = in.count(), count = in.count();
        need(report < cells && count <= volume && count <= directions,
             "invalid die report or directions");
        std::array<std::size_t, 3> q{
            report / size[2] / size[1], report / size[2] % size[1], report % size[2]};
        for (int d = 0; d < 3; ++d)
            need(q[d] >= box.lo[d] && q[d] < box.hi[d], "report outside die");
        for (const auto& [other, b] : hosts) {
            (void)other;
            bool overlap = true;
            for (int d = 0; d < 3; ++d)
                overlap = overlap && box.lo[d] < b.hi[d] && b.lo[d] < box.hi[d];
            need(!overlap, "overlapping dies");
        }
        need(hosts.emplace(key, box).second, "duplicate die ID");
        directions -= count;
        remainingCells -= volume;
    }
    need(directions <= remainingCells, "inconsistent directions");
    for (std::size_t i = 0; i < cells; ++i)
        need(in.number<double>() > 0, "invalid Kelvin");
    if (in.eof()) {
        need(!zero, "zero triple without bc6");
        return field;
    }
    need(zero, "bc6 requires zero legacy triple");
    Cursor lines(in.rest());
    {
        Cursor line(lines.line());
        need(line.token() == "bc6/1", "unknown segment");
        line.end();
    }
    field.segment = true;
    for (int i = 0; i < 6; ++i) {
        Cursor line(lines.line());
        auto& face = field.faces[std::size_t(i)];
        need(line.token() == names[std::size_t(i)], "wrong face order");
        face.kind = line.token();
        need(face.kind == "adiabatic" || face.kind == "fixed" || face.kind == "convective",
             "invalid boundary kind");
        const int count = face.kind == "convective" ? 2 : face.kind == "fixed" ? 1 : 0;
        for (int k = 0; k < count; ++k) {
            auto value = line.number<double>();
            need(value > 0, "nonpositive boundary parameter");
            face.parameters.push_back(value);
        }
        line.end();
    }
    std::size_t count;
    {
        Cursor line(lines.line());
        need(line.token() == "sources", "missing sources");
        count = line.count();
        line.end();
    }
    need(count <= 100000 && count <= lines.rest().size() / 2, "invalid source count");
    double sum = 0;
    for (std::size_t i = 0; i < count; ++i) {
        Cursor line(lines.line());
        auto key = id(line);
        Source source;
        source.host = id(line);
        need(hosts.contains(source.host), "unknown host");
        source.kind = line.token();
        source.face = line.token();
        need((source.kind == "volume" && source.face == "-") ||
                 (source.kind == "surface" &&
                  std::find(names.begin(), names.end(), source.face) != names.end()),
             "invalid source support");
        source.watts = line.number<double>();
        need(source.watts >= 0 && (source.kind == "volume" || source.watts > 0),
             "invalid source W");
        line.end();
        need(field.sources.emplace(key, source).second, "duplicate source ID");
        sum += source.watts;
    }
    // product.cpp (92df81cb):406；源头 audit.cpp (9f98df84):184-185。
    // 与求解器现有 injected/input 热平衡相同的严格绝对容差，不设新值。
    need(std::isfinite(sum) && std::abs(sum - field.power) < 1e-9, "source W sum mismatch");
    {
        Cursor line(lines.line());
        need(line.token() == "end", "missing end");
        line.end();
    }
    lines.end();
    return field;
}
} // namespace
QJsonObject classify_fields(std::string_view left, std::string_view right) {
    auto a = decode(left), b = decode(right);
    QJsonArray classes, labels, boundary, sourceChanges, power;
    if (!a.segment || !b.segment) {
        classes.append("LEGACY_INSUFFICIENT");
        labels.append(QString::fromUtf8("旧格式、六面证据不足"));
    } else {
        for (int i = 0; i < 6; ++i) {
            const auto& x = a.faces[std::size_t(i)];
            const auto& y = b.faces[std::size_t(i)];
            if (x == y)
                continue;
            boundary.append(QJsonObject{
                {"face", names[std::size_t(i)]}, {"old", x.json(i)}, {"new", y.json(i)}});
            labels.append(QString::fromUtf8("边界变更：%1 %2→%3")
                              .arg(names[std::size_t(i)], x.label(), y.label()));
        }
        if (!boundary.isEmpty())
            classes.append("BOUNDARY_CHANGED");
        for (const auto& [key, x] : a.sources) {
            auto p = b.sources.find(key);
            if (p == b.sources.end() || !x.identity(p->second))
                sourceChanges.append(QJsonObject{
                    {"source_id", text(key)},
                    {"old", x.json(key)},
                    {"new",
                     p == b.sources.end() ? QJsonValue() : QJsonValue(p->second.json(key))}});
            if (p != b.sources.end() && x.watts != p->second.watts)
                power.append(QJsonObject{
                    {"source_id", text(key)}, {"old_W", x.watts}, {"new_W", p->second.watts}});
        }
        for (const auto& [key, y] : b.sources)
            if (!a.sources.contains(key))
                sourceChanges.append(QJsonObject{
                    {"source_id", text(key)}, {"old", QJsonValue()}, {"new", y.json(key)}});
        if (!sourceChanges.isEmpty()) {
            classes.append("SOURCE_SET_CHANGED");
            labels.append(QString::fromUtf8("热源集合变更"));
        }
        if (boundary.isEmpty() && sourceChanges.isEmpty() && !power.isEmpty()) {
            classes.append("POWER_REVISION");
            for (const auto& v : power) {
                const auto p = v.toObject();
                labels.append(QString::fromUtf8("功率改版：%1 %2W→%3W")
                                  .arg(p["source_id"].toString(),
                                       QString::number(p["old_W"].toDouble(), 'g', 17),
                                       QString::number(p["new_W"].toDouble(), 'g', 17)));
            }
        }
    }
    return {{"classes", classes},
            {"labels", labels},
            {"boundaryChanges", boundary},
            {"sourceChanges", sourceChanges},
            {"powerChanges", power},
            {"left", a.json()},
            {"right", b.json()}};
}
} // namespace spike
