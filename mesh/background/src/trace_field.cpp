#include "chipcae/mesh/background/trace_analysis.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <istream>
#include <limits>
#include <locale>
#include <ostream>

namespace chipcae::mesh::trace {
namespace {
constexpr auto magic = "trace_field/1";
constexpr auto method = "cc_struct_tpfa/1";
constexpr auto max_count = std::numeric_limits<std::uint32_t>::max();

Error invalid() {
    return {"trace_field", "invalid or incomplete mapped field"};
}
bool signature_ok(const std::string& signature) {
    return signature.size() == 64 &&
           signature.find_first_not_of("0123456789abcdef") == std::string::npos;
}
bool material_ok(Kind kind, const std::array<Real, 3>& k) {
    return std::all_of(k.begin(), k.end(), [](Real v) { return std::isfinite(v) && v > 0; }) &&
           (kind == Kind::diag3 ||
            (!(k[0] < k[1] || k[0] > k[1]) && !(k[0] < k[2] || k[0] > k[2])));
}
bool cell_ok(size_t id,
             size_t nm,
             unsigned through,
             unsigned direction,
             unsigned unconfirmed,
             unsigned axes,
             unsigned level) {
    return id < nm && through <= 7 && direction <= 1 && unconfirmed <= 1 && axes <= 3 &&
           (axes ? ((level >= 1 && level <= 31) || level == 255) : level == 0);
}
bool dims_ok(size_t nx, size_t ny, size_t nz, size_t nm) {
    return nx && ny && nz && nx <= max_count / ny && nx * ny <= max_count / nz && nm &&
           nm <= nx * ny * nz;
}
} // namespace

Expected<bool> write_n1_mapping(std::ostream& output, const Mapping& m) try {
    const auto& p = m.projection;
    const auto& [x, y, z] = p.grid;
    if (!output || x.empty() || y.empty() || z.empty() ||
        !(m.kind == Kind::diag3 || m.kind == Kind::scalar))
        return invalid();
    const auto nx = x.size() - 1, ny = y.size() - 1, nz = z.size() - 1, nm = m.materials.size();
    if (!dims_ok(nx, ny, nz, nm))
        return invalid();
    const auto count = nx * ny * nz;
    if (p.material.size() != count || p.direction.size() != count ||
        std::count(p.direction.begin(), p.direction.end(), 1) !=
            static_cast<std::ptrdiff_t>(m.direction_count))
        return invalid();

    std::ostream out(output.rdbuf());
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<Real>::max_digits10) << nx << ' ' << ny << ' '
        << nz << '\n';
    for (const auto* axis : {&x, &y, &z}) {
        for (size_t i = 0; i < axis->size(); ++i) {
            auto v = (*axis)[i];
            if (!std::isfinite(v) || (i && !(v > (*axis)[i - 1])))
                return invalid();
            if (i)
                out << ' ';
            out << v;
        }
        out << '\n';
    }
    out << (m.kind == Kind::diag3 ? "diag3" : "scalar") << ' ' << nm << '\n';
    for (const auto& k : m.materials) {
        if (!material_ok(m.kind, k))
            return invalid();
        out << k[0] << ' ' << k[1] << ' ' << k[2] << '\n';
    }
    for (auto id : p.material) {
        if (id >= nm)
            return invalid();
        out << id << ' ';
    }
    out << '\n' << m.direction_count << '\n';
    for (auto flag : p.direction) {
        if (flag > 1)
            return invalid();
        out << +flag << ' ';
    }
    out << '\n';
    if (!out.flush())
        return invalid();
    return true;
} catch (const std::ios_base::failure&) {
    return invalid();
}

Expected<bool> write_field(std::ostream& output, const Analysis& a) try {
    const auto& m = a.mapping;
    const auto& p = m.projection;
    const auto count = p.material.size(), nm = m.materials.size();
    if (!signature_ok(m.signature) || (a.strip_correction && m.kind != Kind::diag3) ||
        p.through.size() != count || p.unconfirmed.size() != count ||
        a.refinement.size() != count || !write_n1_mapping(output, m))
        return invalid();
    std::ostream out(output.rdbuf());
    out.imbue(std::locale::classic());
    out << magic << ' ' << method << ' ' << a.strip_correction << ' ' << m.signature << '\n';
    for (size_t i = 0; i < count; ++i) {
        const auto r = a.refinement[i];
        if (!cell_ok(
                p.material[i], nm, p.through[i], p.direction[i], p.unconfirmed[i], r.axes, r.level))
            return invalid();
        out << +p.through[i] << ' ' << +p.unconfirmed[i] << ' ' << +r.axes << ' ' << +r.level
            << '\n';
    }
    if (!out.flush())
        return invalid();
    return true;
} catch (const std::ios_base::failure&) {
    return invalid();
}

Expected<Field> read_field(std::istream& input) try {
    if (!input)
        return invalid();
    std::istream in(input.rdbuf());
    in.imbue(std::locale::classic());
    Field f{};
    std::string version, solver, kind;
    size_t nx, ny, nz, nm;
    if (!(in >> nx >> ny >> nz) || !dims_ok(nx, ny, nz, 1))
        return invalid();
    auto axis = [&](std::vector<Real>& values, size_t n) {
        for (size_t i = 0; i <= n; ++i) {
            Real v;
            if (!(in >> v) || !std::isfinite(v) || (i && !(v > values.back())))
                return false;
            values.push_back(v);
        }
        return true;
    };
    if (!axis(f.grid.x, nx) || !axis(f.grid.y, ny) || !axis(f.grid.z, nz))
        return invalid();
    if (!(in >> std::setw(32) >> kind >> nm) || !(kind == "diag3" || kind == "scalar") ||
        !dims_ok(nx, ny, nz, nm))
        return invalid();
    f.kind = kind == "diag3" ? Kind::diag3 : Kind::scalar;
    for (size_t i = 0; i < nm; ++i) {
        std::array<Real, 3> k;
        if (!(in >> k[0] >> k[1] >> k[2]) || !material_ok(f.kind, k))
            return invalid();
        f.materials.push_back(k);
    }
    const auto count = nx * ny * nz;
    for (size_t i = 0; i < count; ++i) {
        std::uint32_t id;
        if (!(in >> id) || id >= nm)
            return invalid();
        f.material.push_back(id);
    }
    size_t warnings;
    if (!(in >> warnings) || warnings > count)
        return invalid();
    for (size_t i = 0; i < count; ++i) {
        unsigned flag;
        if (!(in >> flag) || flag > 1 || flag > warnings)
            return invalid();
        warnings -= flag;
        f.direction.push_back(static_cast<std::uint8_t>(flag));
    }
    if (warnings ||
        !(in >> std::setw(32) >> version >> std::setw(32) >> solver >> f.strip_correction >>
          std::setw(65) >> f.signature) ||
        version != magic || solver != method || !signature_ok(f.signature) ||
        (f.strip_correction && f.kind != Kind::diag3))
        return invalid();
    for (size_t i = 0; i < count; ++i) {
        unsigned through, unconfirmed, axes, level;
        if (!(in >> through >> unconfirmed >> axes >> level) ||
            !cell_ok(f.material[i], nm, through, f.direction[i], unconfirmed, axes, level))
            return invalid();
        f.through.push_back(static_cast<std::uint8_t>(through));
        f.unconfirmed.push_back(static_cast<std::uint8_t>(unconfirmed));
        f.refinement.push_back({static_cast<std::uint8_t>(axes), static_cast<std::uint8_t>(level)});
    }
    in >> std::ws;
    if (!in.eof() || in.bad())
        return invalid();
    return f;
} catch (const std::ios_base::failure&) {
    return invalid();
}
} // namespace chipcae::mesh::trace
