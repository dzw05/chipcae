#pragma once
#include <array>
#include <bit>
#include <chipcae/io/screen_receipt/codec.hpp>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <set>
namespace chipcae::io::screen_receipt {
namespace fs = std::filesystem;
using I = std::int64_t;
using V = std::array<double, 3>;
using Dims = std::vector<std::size_t>;
inline constexpr const char* attachments[] = {
    "artifacts/audit.h5", "artifacts/field.vtkhdf", "artifacts/model.json"};
inline void require(bool condition, const std::string& why) {
    if (!condition)
        throw CodecError({"INTEGRITY_FAILED", attachments[0], "/files/0", why});
}
// ojson preserves insertion order, but I25 only assigns order to arrays.
// Walk objects by key without serializing two copies of the complete package.
inline bool same_value(const Json& a, const Json& b) {
    if (a.is_object()) {
        if (!b.is_object() || a.size() != b.size())
            return false;
        for (const auto& m : a.object_range())
            if (!b.contains(m.key()) || !same_value(m.value(), b.at(m.key())))
                return false;
        return true;
    }
    if (a.is_array()) {
        if (!b.is_array() || a.size() != b.size())
            return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (!same_value(a.at(i), b.at(i)))
                return false;
        return true;
    }
    if (a.is_double() && b.is_double())
        return std::bit_cast<std::uint64_t>(a.as<double>()) ==
               std::bit_cast<std::uint64_t>(b.as<double>());
    return a == b;
}
inline void keys(const Json& j, std::initializer_list<const char*> names) {
    require(j.is_object() && j.size() == names.size(), "wrong object inventory");
    for (auto n : names)
        require(j.contains(n), std::string("missing ") + n);
}
struct Array {
    std::string type;
    Dims shape;
    std::string bytes;
    std::size_t width() const {
        return type == "u1" ? 1 : type == "hex" ? 96 : type == "json" ? bytes.size() : 8;
    }
    std::size_t size() const { return type == "json" ? 1 : bytes.size() / width(); }
    I integer(std::size_t p) const {
        require(p < size() && (type == "i8" || type == "u1"), "integer index or type");
        if (type == "u1")
            return static_cast<unsigned char>(bytes[p]);
        I v;
        std::memcpy(&v, bytes.data() + 8 * p, 8);
        return v;
    }
    double real(std::size_t p) const {
        require(p < size() && type == "f8", "real index or type");
        double v;
        std::memcpy(&v, bytes.data() + 8 * p, 8);
        return v;
    }
    Json descriptor(const std::string& path) const {
        return Json{
            jsoncons::json_object_arg,
            {{"path", path}, {"dtype", type}, {"shape", shape}, {"sha256", byte_hash(bytes)}}};
    }
    bool operator==(const Array&) const = default;
};
static_assert(std::endian::native == std::endian::little);
struct Tables : std::map<std::string, Array> {
    void add(const std::string& name,
             const std::string& type,
             const void* ptr,
             std::size_t width,
             std::size_t columns) {
        auto& a = (*this)[name];
        if (a.type.empty()) {
            a.type = type;
            a.shape = {0};
            if (columns > 1)
                a.shape.push_back(columns);
        }
        require(a.type == type && width == a.width(), "column type changed");
        a.bytes.append(static_cast<const char*>(ptr), width);
        a.shape.front() = a.size() / columns;
    }
    void i(const std::string& n, I v, std::size_t cols = 1) { add(n, "i8", &v, 8, cols); }
    void u(const std::string& n, unsigned char v) { add(n, "u1", &v, 1, 1); }
    void f(const std::string& n, double v, std::size_t cols = 1) {
        require(std::isfinite(v), n);
        add(n, "f8", &v, 8, cols);
    }
    void xyz(const std::string& n, const V& v) {
        for (double x : v)
            f(n, x, 3);
    }
    void json(const std::string& n, const Json& j) { (*this)[n] = {"json", {}, canonical(j)}; }
    void exact(const std::string& n, long double value);
    const Array& get(const std::string& n, const std::string& type, const Dims& dims) const {
        auto& a = at(n);
        require(a.type == type && a.shape == dims, n + " has wrong type or shape");
        return a;
    }
};
struct Package {
    Tables data;
    Json regions = Json(jsoncons::json_array_arg), cells = Json(jsoncons::json_array_arg), loads,
         checks, order, mg = nullptr;
    std::size_t dofs = 0;
};
using FaultHook = std::function<void(std::string_view)>;
struct Snapshot {
    fs::path path;
    explicit Snapshot(const fs::path&);
    ~Snapshot();
    Snapshot(const Snapshot&) = delete;
    Snapshot& operator=(const Snapshot&) = delete;
};
struct Publication {
    fs::path root, stage;
    std::string attempt;
    FaultHook hook;
    bool installed = false, committed = false;
    Publication(const fs::path&, std::string, FaultHook);
    ~Publication();
    void checkpoint(std::string_view) const;
    void put(const fs::path&, const std::string&) const;
    void sync_file(const fs::path&) const;
    void stage_case(const Json&) const;
    void install();
    void finish(const Json&);
};
Json file_record(const fs::path&, const std::string&);
Json read_document(const fs::path&);
void write_hdf(const fs::path&, bool, const Json&, const Tables&);
void read_hdf(const fs::path&, bool, const Json&, Tables&);
Package structured(const Json&, const Json&, const Tables&, bool);
Package hmm(const Json&, const Json&, const Tables&);
Tables descriptors(const Json&);
void sources(Package&, const Json&, const Tables&, const Json&, bool);
void validate_case(const Json&);
Json validate_binding(const Json&, const Json&, const Json&);
void balances(Package&,
              const Json&,
              const std::vector<long double>&,
              const std::array<long double, 6>&,
              long double,
              long double);
} // namespace chipcae::io::screen_receipt
