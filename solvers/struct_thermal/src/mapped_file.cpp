#include "chipcae/solvers/struct_thermal/mapped_file.hpp"

#include "limits.hpp"

#include <cctype>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <locale>
#include <stdexcept>

namespace chipcae::solvers::struct_thermal {
namespace {
void require(bool ok, const char* reason) {
    if (!ok)
        throw std::invalid_argument(reason);
}
class Reader {
    std::ifstream in;
    std::uintmax_t remaining;
    char token[96];
    int get() {
        int c = in.get();
        if (c != EOF) {
            require(remaining > 0, "file grew while reading");
            --remaining;
        } else
            require(in.eof() && !in.bad() && remaining == 0, "short read");
        return c;
    }

public:
    explicit Reader(const std::filesystem::path& path) {
        require(std::filesystem::is_regular_file(path), "expected regular mapping file");
        remaining = std::filesystem::file_size(path);
        require(remaining <= 512ULL * 1024 * 1024, "mapping file too large");
        in.open(path, std::ios::binary);
        require(bool(in), "cannot open mapping file");
    }
    std::string_view word() {
        std::size_t n = 0;
        int c = get();
        while (c != EOF && std::isspace(static_cast<unsigned char>(c)))
            c = get();
        while (c != EOF && !std::isspace(static_cast<unsigned char>(c))) {
            require(n < sizeof token, "oversized mapping token");
            token[n++] = char(c);
            c = get();
        }
        return {token, n};
    }
    template <class T>
    T number() {
        T value{};
        const auto s = word();
        auto r = std::from_chars(s.data(), s.data() + s.size(), value);
        require(!s.empty() && r.ec == std::errc{} && r.ptr == s.data() + s.size() &&
                    std::isfinite(value),
                "invalid mapping number");
        return value;
    }
    void available(std::size_t count) const {
        require(count <= remaining / 2 + remaining % 2, "truncated mapping array");
    }
};
} // namespace
mesh::Expected<Problem> read_mapped_file(const std::filesystem::path& path, std::size_t limit) try {
    Reader in(path);
    require(in.word() == "chipcae.mapped-problem/1", "unsupported mapped_problem version");
    auto name = in.word();
    require(name == "diag3" || name == "scalar", "unsupported mapping tensor");
    const auto kind = name == "diag3" ? Tensor::diag3 : Tensor::scalar;
    const auto nx = in.number<std::size_t>(), ny = in.number<std::size_t>(),
               nz = in.number<std::size_t>();
    require(detail::dimensions(nx, ny, nz, limit), "invalid mapping dimensions or limit");
    in.available(nx + ny + nz + 3);
    Field x(nx + 1), y(ny + 1), z(nz + 1);
    for (auto* axis : {&x, &y, &z})
        for (auto& v : *axis)
            v = in.number<double>();
    auto count = in.number<std::size_t>();
    require(count > 0 && count <= limit, "invalid mapping material count");
    in.available(3 * count + 2 * nx * ny * nz + 1);
    std::vector<Triple> table(count);
    for (auto& k : table)
        for (auto& v : k)
            v = in.number<double>();
    std::vector<std::uint32_t> ids(nx * ny * nz);
    for (auto& id : ids)
        id = in.number<std::uint32_t>();
    const auto warning = in.number<std::size_t>();
    std::vector<std::uint8_t> flags(ids.size());
    for (auto& flag : flags) {
        auto v = in.number<unsigned>();
        require(v <= 1, "invalid direction flag");
        flag = static_cast<std::uint8_t>(v);
    }
    require(in.word().empty(), "trailing mapping data");
    return mapped_problem(kind, x, y, z, table, ids, flags, warning, limit);
} catch (const std::exception& e) {
    return mesh::Error{"mapped_problem", e.what()};
}
mesh::Expected<bool> write_mapped_file(const std::filesystem::path& path, const Problem& p) try {
    require(p.sources.empty() && p.surface_sources.empty() && p.boundaries.empty(),
            "mapping exchange must not discard conditions");
    require(!p.materials.empty(), "empty mapping materials");
    auto kind = p.materials.front().tensor;
    std::vector<Triple> table;
    for (auto m : p.materials) {
        require(m.tensor == kind, "mixed mapping tensors");
        table.push_back(m.k);
    }
    std::size_t warning = 0;
    for (auto f : p.direction) {
        require(f <= 1, "invalid direction flag");
        warning += f;
    }
    auto validated = mapped_problem(kind, p.x, p.y, p.z, table, p.material, p.direction, warning);
    if (!validated)
        return validated.error();
    require(!std::filesystem::exists(path), "mapping output already exists");
    std::ofstream out(path);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << "chipcae.mapped-problem/1\n"
        << (kind == Tensor::diag3 ? "diag3" : "scalar") << '\n'
        << p.x.size() - 1 << ' ' << p.y.size() - 1 << ' ' << p.z.size() - 1 << '\n';
    auto line = [&](const auto& values) {
        for (auto v : values)
            out << +v << ' ';
        out << '\n';
    };
    line(p.x);
    line(p.y);
    line(p.z);
    out << table.size() << '\n';
    for (const auto& k : table)
        line(k);
    line(p.material);
    out << warning << '\n';
    line(p.direction);
    out.close();
    return true;
} catch (const std::exception& e) {
    return mesh::Error{"mapped_problem", e.what()};
}
} // namespace chipcae::solvers::struct_thermal
