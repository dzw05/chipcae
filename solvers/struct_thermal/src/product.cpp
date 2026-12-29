#include "limits.hpp"
#include "mode.hpp"
#include "native_boundary.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chipcae/io/file_sha256.hpp>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>

namespace {
constexpr std::uintmax_t max_field_bytes = 512ULL * 1024 * 1024;
using namespace chipcae::solvers::struct_thermal;
using namespace chipcae::solvers::struct_thermal::detail;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::invalid_argument(message);
}

// Keep even malformed tokens bounded. Check counts against both the storage
// budget and bytes remaining in the file before allocating a table.
class Reader {
    std::ifstream file;
    std::istringstream memory;
    std::istream* in = &file;
    std::uintmax_t remaining;
    char buffer[96];
    std::string saved;
    bool replay = false;
    int get() {
        int c = in->get();
        if (c != EOF) {
            require(remaining > 0, "file grew while reading");
            --remaining;
        } else
            require(in->eof() && !in->bad() && !remaining, "short read");
        return c;
    }
    int first() {
        int c = get();
        while (c != EOF && std::isspace(c))
            c = get();
        return c;
    }

public:
    explicit Reader(const char* path) {
        require(std::filesystem::is_regular_file(path), "expected regular input file");
        remaining = std::filesystem::file_size(path);
        require(remaining <= max_field_bytes, "file too large");
        file.open(path, std::ios::binary);
        require(bool(file), "cannot open input");
    }
    explicit Reader(std::string bytes) : memory(std::move(bytes)), in(&memory) {
        remaining = memory.view().size();
        require(remaining <= max_field_bytes, "file too large");
    }
    std::string_view token() {
        if (replay) {
            replay = false;
            return saved;
        }
        std::size_t n = 0;
        for (int c = first(); c != EOF && !std::isspace(c); c = get()) {
            require(n < sizeof buffer, "oversized token");
            buffer[n++] = char(c);
        }
        require(n > 0, "unexpected end of input");
        return {buffer, n};
    }
    bool native_v2() {
        saved = token();
        if (saved == "chipcae.native-input/2")
            return true;
        replay = true;
        return false;
    }
    template <class T>
    T number() {
        T value{};
        auto s = token();
        auto last = s.data() + s.size();
        auto r = std::from_chars(s.data(), last, value);
        require(r.ec == std::errc{} && r.ptr == last && std::isfinite(value), "invalid number");
        return value;
    }
    std::size_t index() { return number<std::size_t>(); }
    void available(std::size_t count) const {
        require(count <= remaining / 2 + remaining % 2, "truncated array");
    }
    Triple triple() { return {number<double>(), number<double>(), number<double>()}; }
    bool eof() {
        int c = first();
        if (c == EOF)
            return true;
        in->putback(char(c));
        ++remaining;
        return false;
    }
    void finish() { require(eof(), "trailing data"); }
};

using Index = std::array<std::size_t, 3>;
Index indices(Reader& in) {
    return {in.index(), in.index(), in.index()};
}

struct Die {
    Index lo, hi;
    std::size_t report, direction_count = 0;
    bool contains(const Index& q) const {
        for (int d = 0; d < 3; ++d)
            if (q[d] < lo[d] || q[d] >= hi[d])
                return false;
        return true;
    }
};
struct NativeBoundary {
    std::string kind = "adiabatic";
    double temperature_K = 0, h = 0;
};
struct NativeSource {
    std::string id, target_die_id;
    Source region;
    int face = -1; // -1: volume; otherwise -x,+x,-y,+y,-z,+z.
};
struct NativeInput {
    bool v2 = false, explicit6 = false;
    std::array<NativeBoundary, 6> boundaries;
    std::vector<NativeSource> volumes, surfaces;
};
struct Frame {
    NativeInput native;
    Index size;
    Triple boundary{}; // bottom_K, ambient_K, h
    double power_W = 0;
    std::size_t direction_count = 0;
    Field axis[3], temperature;
    std::map<std::string, Die> dies;
    std::size_t cells() const { return size[0] * size[1] * size[2]; }
    std::size_t id(Index q) const { return (q[0] * size[1] + q[1]) * size[2] + q[2]; }
    Index position(std::size_t c) const {
        return {c / size[2] / size[1], c / size[2] % size[1], c % size[2]};
    }
    Triple center(std::size_t c) const {
        auto q = position(c);
        Triple t{};
        for (int d = 0; d < 3; ++d)
            t[d] = std::midpoint(axis[d][q[d]], axis[d][q[d] + 1]);
        return t;
    }
    std::optional<double> sample(const Die& die, Triple t) const {
        Index q{};
        for (int d = 0; d < 3; ++d) {
            auto& v = axis[d];
            if (t[d] < v.front() || t[d] >= v.back())
                return {};
            q[d] = std::size_t(std::upper_bound(v.begin(), v.end(), t[d]) - v.begin() - 1);
        }
        if (!die.contains(q))
            return {};
        return temperature[id(q)];
    }
    std::size_t peak(const Die& die) const {
        auto best = id(die.lo);
        for (auto i = die.lo[0]; i < die.hi[0]; ++i)
            for (auto j = die.lo[1]; j < die.hi[1]; ++j)
                for (auto k = die.lo[2]; k < die.hi[2]; ++k) {
                    auto c = id({i, j, k});
                    if (temperature[c] > temperature[best])
                        best = c;
                }
        return best;
    }
};

Frame grid(Reader& in, std::size_t max_cells) {
    Frame f;
    f.native.v2 = in.native_v2();
    f.size = indices(in);
    require(dimensions(f.size[0], f.size[1], f.size[2], max_cells),
            "invalid grid or storage limit exceeded");
    in.available(f.size[0] + f.size[1] + f.size[2] + 3);
    for (int d = 0; d < 3; ++d) {
        auto& v = f.axis[d];
        v.resize(f.size[d] + 1);
        for (auto& t : v)
            t = in.number<double>();
        require(valid_axis(v), "invalid axis");
    }
    return f;
}

// Input has one flag per cell. Saved fields have a count per die.
void read_dies(Reader& in, Frame& f, std::span<const std::uint8_t> flags = {}) {
    auto remaining_flags = f.direction_count;
    auto remaining_cells = f.cells();
    auto count = in.index();
    require(count > 0 && count <= 4096 && count <= f.cells(), "invalid die count");
    in.available(8 * count);
    std::vector<bool> used(f.cells());
    while (count--) {
        std::string name(in.token());
        for (unsigned char c : name)
            require(std::isalnum(c) || c == '_' || c == '-' || c == '.', "invalid die id");
        Die die{indices(in), indices(in), in.index()};
        for (int d = 0; d < 3; ++d)
            require(die.lo[d] < die.hi[d] && die.hi[d] <= f.size[d], "invalid die box");
        require(die.report < f.cells() && die.contains(f.position(die.report)),
                "invalid report point");
        if (flags.empty())
            die.direction_count = in.index();
        std::size_t volume = 0;
        for (auto i = die.lo[0]; i < die.hi[0]; ++i)
            for (auto j = die.lo[1]; j < die.hi[1]; ++j)
                for (auto k = die.lo[2]; k < die.hi[2]; ++k) {
                    auto c = f.id({i, j, k});
                    require(!used[c], "overlapping dies");
                    used[c] = true;
                    ++volume;
                    if (!flags.empty() && flags[c])
                        ++die.direction_count;
                }
        require(die.direction_count <= volume && die.direction_count <= remaining_flags,
                "invalid die direction count");
        remaining_flags -= die.direction_count;
        remaining_cells -= volume;
        require(f.dies.emplace(name, die).second, "duplicate die id");
    }
    require(remaining_flags <= remaining_cells, "inconsistent direction counts");
}

Problem problem_v1(Reader& in, Frame& f, std::size_t max_cells) {
    auto kind = in.token();
    require(kind == "diag3" || kind == "scalar", "UNSUPPORTED mapping kind");
    Tensor tensor = kind == "scalar" ? Tensor::scalar : Tensor::diag3;
    auto n = in.index();
    require(n > 0 && n <= max_cells, "invalid material count");
    in.available(3 * n + 2 * f.cells() + 1);
    std::vector<Triple> materials(n);
    for (auto& k : materials)
        k = in.triple();
    std::vector<std::uint32_t> ids(f.cells());
    for (auto& id : ids)
        id = in.number<std::uint32_t>();
    auto warning = in.index();
    std::vector<std::uint8_t> direction(f.cells());
    for (auto& flag : direction)
        flag = in.number<std::uint8_t>();
    auto mapped = mapped_problem(
        tensor, f.axis[0], f.axis[1], f.axis[2], materials, ids, direction, warning, max_cells);
    if (!mapped)
        throw std::invalid_argument(mapped.error().reason);
    if (warning)
        std::cerr << "方向性未表达、需局部精算或升级 direction_count=" << warning << '\n';
    auto p = std::move(mapped.value());
    p.bottom_K = in.number<double>();
    p.ambient_K = in.number<double>();
    p.h = in.number<double>();
    auto sources = in.index();
    require(sources <= max_sources, "too many sources");
    in.available(7 * sources);
    p.sources.resize(sources);
    for (auto& s : p.sources)
        s = {in.triple(), in.triple(), in.number<double>()};
    f.boundary = {p.bottom_K, p.ambient_K, p.h};
    f.direction_count = warning;
    read_dies(in, f, p.direction);
    in.finish();
    return p;
}

#include "native_v2_reader.hpp"

Problem problem(Reader& in, Frame& f, std::size_t max_cells) {
    return f.native.v2 ? problem_v2(in, f, max_cells) : problem_v1(in, f, max_cells);
}

void save(const Frame& f, const char* path) {
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path);
    out << std::setprecision(17) << "cc_struct_tpfa/1-K-v2\n";
    auto line = [&](const auto& v) {
        for (auto t : v)
            out << t << ' ';
        out << '\n';
    };
    line(f.size);
    for (auto& v : f.axis)
        line(v);
    line(f.native.explicit6 ? Triple{0, 0, 0} : f.boundary);
    out << f.power_W << ' ' << f.direction_count << '\n';
    out << f.dies.size() << '\n';
    for (auto& [name, die] : f.dies) {
        out << name << ' ';
        line(die.lo);
        line(die.hi);
        out << die.report << ' ' << die.direction_count << '\n';
    }
    for (double t : f.temperature)
        out << t << '\n';
    if (f.native.explicit6) {
        out << "bc6/1\n";
        for (std::size_t side = 0; side < 6; ++side) {
            const auto& b = f.native.boundaries[side];
            out << native_faces[side] << ' ' << b.kind;
            if (b.kind != "adiabatic")
                out << ' ' << b.temperature_K;
            if (b.kind == "convective")
                out << ' ' << b.h;
            out << '\n';
        }
        out << "sources " << f.native.volumes.size() + f.native.surfaces.size() << '\n';
        auto sources = [&](const auto& inventory) {
            for (const auto& source : inventory) {
                out << source.id << ' ' << source.target_die_id << ' ';
                if (source.face < 0)
                    out << "volume -";
                else
                    out << "surface " << native_faces[std::size_t(source.face)];
                out << ' ' << source.region.watts << '\n';
            }
        };
        sources(f.native.volumes);
        sources(f.native.surfaces);
        out << "end\n";
    }
    require(out.tellp() >= 0 && std::uintmax_t(out.tellp()) <= max_field_bytes,
            "saved field exceeds reader size limit");
    out.close();
}

Frame load(const char* path, std::size_t max_cells) {
    Reader in(path);
    require(in.token() == "cc_struct_tpfa/1-K-v2",
            "expected v2 field with conditions, rerun solve");
    Frame f = grid(in, max_cells);
    f.boundary = in.triple();
    const bool zero_boundary = f.boundary == Triple{0, 0, 0};
    for (double v : f.boundary)
        require(zero_boundary || v > 0, "invalid boundary");
    f.power_W = in.number<double>();
    f.direction_count = in.index();
    require(f.power_W >= 0 && f.direction_count <= f.cells(), "invalid power or direction count");
    read_dies(in, f);
    in.available(f.cells());
    f.temperature.resize(f.cells());
    for (auto& t : f.temperature) {
        t = in.number<double>();
        require(t > 0, "invalid Kelvin");
    }
    if (!in.eof()) {
        require(in.token() == "bc6/1", "unknown field segment");
        require(zero_boundary, "bc6 requires zero legacy boundary");
        f.native.explicit6 = true;
        for (int side = 0; side < 6; ++side) {
            require(native_face(in) == side, "invalid boundary face order");
            auto& b = f.native.boundaries[std::size_t(side)];
            b.kind = in.token();
            require(b.kind == "adiabatic" || b.kind == "fixed" || b.kind == "convective",
                    "invalid boundary kind");
            if (b.kind != "adiabatic") {
                b.temperature_K = in.number<double>();
                require(b.temperature_K > 0, "invalid boundary temperature");
            }
            if (b.kind == "convective") {
                b.h = in.number<double>();
                require(b.h > 0, "invalid boundary h");
            }
        }
        require(in.token() == "sources", "missing source inventory");
        auto count = in.index();
        require(count <= max_sources, "too many sources");
        in.available(5 * count);
        std::set<std::string> ids;
        double total = 0;
        while (count--) {
            NativeSource source;
            source.id = native_id(in);
            require(ids.insert(source.id).second, "duplicate source id");
            source.target_die_id = native_id(in);
            require(f.dies.contains(source.target_die_id), "unknown source host");
            const std::string kind(in.token());
            require(kind == "volume" || kind == "surface", "invalid source kind");
            if (kind == "volume")
                require(in.token() == "-", "invalid volume face");
            else
                source.face = native_face(in);
            source.region.watts = in.number<double>();
            require(source.region.watts >= 0 && (kind == "volume" || source.region.watts > 0),
                    "invalid source power");
            total += source.region.watts;
            (kind == "volume" ? f.native.volumes : f.native.surfaces).push_back(source);
        }
        // Same absolute conservation tolerance as audit.cpp's injected/input balance.
        require(std::isfinite(total) && std::abs(total - f.power_W) < 1e-9,
                "source total differs from power_W");
        require(in.token() == "end", "missing segment end");
    } else
        require(!zero_boundary, "zero boundary requires bc6/1");
    in.finish();
    return f;
}

void coordinates(Triple t) {
    for (double x : t)
        std::cout << ',' << x;
}
// Direct face quadrature on the specified receiving side. No thickness is introduced.
Field surface_loads(const Frame& f, double& watts, std::ostream& audit) {
    Field loads(f.cells(), 0);
    std::map<std::string, double> die_watts;
    for (const auto& v : f.native.volumes) {
        die_watts[v.target_die_id] += v.region.watts;
        audit << "source_id=" << v.id << " target_die_id=" << v.target_die_id
              << " kind=volume input_W=" << v.region.watts << '\n';
    }
    for (const auto& v : f.native.surfaces) {
        const auto& die = f.dies.at(v.target_die_id);
        const auto& s = v.region;
        const int d = v.face / 2;
        std::size_t lo[3], hi[3];
        double area = 1;
        for (int a = 0; a < 3; ++a) {
            lo[a] = die.lo[a];
            hi[a] = die.hi[a];
            if (a == d) {
                lo[a] = v.face % 2 ? die.hi[a] - 1 : die.lo[a];
                hi[a] = lo[a] + 1;
            } else {
                area *= s.hi[a] - s.lo[a];
                lo[a] = std::size_t(std::upper_bound(f.axis[a].begin(), f.axis[a].end(), s.lo[a]) -
                                    f.axis[a].begin() - 1);
                hi[a] = std::size_t(std::lower_bound(f.axis[a].begin(), f.axis[a].end(), s.hi[a]) -
                                    f.axis[a].begin());
            }
        }
        long double injected = 0;
        for (auto i = lo[0]; i < hi[0]; ++i)
            for (auto j = lo[1]; j < hi[1]; ++j)
                for (auto k = lo[2]; k < hi[2]; ++k) {
                    std::size_t c[3] = {i, j, k};
                    double overlap = 1;
                    for (int a = 0; a < 3; ++a)
                        if (a != d)
                            overlap *= std::max(0.0,
                                                std::min(s.hi[a], f.axis[a][c[a] + 1]) -
                                                    std::max(s.lo[a], f.axis[a][c[a]]));
                    double w = s.watts * (overlap / area);
                    loads[(i * (f.axis[1].size() - 1) + j) * (f.axis[2].size() - 1) + k] += w;
                    injected += w;
                }
        require(std::abs(double(injected) - s.watts) < 1e-9, "surface injection balance failed");
        watts += s.watts;
        die_watts[v.target_die_id] += s.watts;
        audit << "source_id=" << v.id << " target_die_id=" << v.target_die_id
              << " kind=surface face=" << native_faces[std::size_t(v.face)]
              << " input_W=" << s.watts << " injected_W=" << double(injected) << '\n';
    }
    for (const auto& [id, w] : die_watts)
        audit << "die_id=" << id << " input_W=" << w << '\n';
    return loads;
}
void run(Frame& f, const Problem& p, const char* output, const Options& o) {
    std::optional<Kokkos::ScopeGuard> guard;
    if (!Kokkos::is_initialized())
        guard.emplace();
    detail::BoundarySet boundaries{};
    boundaries.reference = f.boundary[0];
    if (f.native.explicit6)
        for (const auto& face : f.native.boundaries)
            if (face.kind != "adiabatic") {
                boundaries.reference = face.temperature_K;
                break;
            }
    for (int side = 0; side < 6; ++side) {
        const auto& b = f.native.boundaries[std::size_t(side)];
        boundaries.face[side] = {
            b.kind == "adiabatic" ? 0 : (b.kind == "fixed" ? 1 : 2), b.temperature_K, b.h};
    }
    auto loads = surface_loads(f, boundaries.surface_watts, std::cerr);
    boundaries.surface_load = &loads;
    auto solution = f.native.v2 ? detail::solve_native(p, o, boundaries) : solve(p, o);
    if (!solution)
        throw std::runtime_error(solution.error().path + " " + solution.error().reason);
    auto& r = solution.value();
    if (f.native.v2) {
        for (std::size_t i = 0; i < f.native.volumes.size(); ++i)
            std::cerr << "source_id=" << f.native.volumes[i].id
                      << " injected_W=" << r.loads[i].watts << '\n';
        for (const auto& [id, die] : f.dies) {
            long double received = 0, defect = 0;
            for (auto i = die.lo[0]; i < die.hi[0]; ++i)
                for (auto j = die.lo[1]; j < die.hi[1]; ++j)
                    for (auto k = die.lo[2]; k < die.hi[2]; ++k) {
                        auto c = (i * (f.axis[1].size() - 1) + j) * (f.axis[2].size() - 1) + k;
                        received += r.source_W[c];
                        defect += r.balance.cell_W[c];
                    }
            std::cerr << "die_id=" << id << " received_W=" << double(received)
                      << " net_out_W=" << double(received + defect)
                      << " defect_W=" << double(defect) << '\n';
        }
        std::cerr << "input_W=" << r.balance.input_W << " injected_W=" << r.balance.injected_W
                  << " external_W=" << r.balance.external_W;
        for (std::size_t side = 0; side < 6; ++side)
            std::cerr << ' ' << native_faces[side] << "_out_W=" << r.balance.side_W[side];
        std::cerr << '\n';
        // Surface-source readback: every declared surface source by id, face and die,
        // its independently declared power, and the six-face outflow that must carry it.
        long double surface_W = 0, six_W = 0;
        for (const auto& v : f.native.surfaces) {
            surface_W += v.region.watts;
            std::cerr << "readback source_id=" << v.id << " target_die_id=" << v.target_die_id
                      << " face=" << native_faces[std::size_t(v.face)]
                      << " declared_W=" << v.region.watts << '\n';
        }
        for (double w : r.balance.side_W)
            six_W += w;
        std::cerr << "readback surface_sources=" << f.native.surfaces.size()
                  << " surface_declared_W=" << double(surface_W)
                  << " solver_surface_W=" << boundaries.surface_watts
                  << " six_face_out_W=" << double(six_W)
                  << " six_face_defect_W=" << double(six_W) - r.balance.input_W << '\n';
        // Same absolute conservation tolerance as audit.cpp's injected/input balance.
        require(std::abs(double(surface_W) - boundaries.surface_watts) < 1e-9,
                "surface source readback mismatch");
        require(std::abs(double(six_W) - r.balance.input_W) < 1e-9,
                "six-face outflow balance failed");
    }
    f.power_W = r.balance.input_W;
    std::cerr << std::setprecision(17) << "residual=" << r.true_relative_residual
              << " iterations=" << r.iterations << " global_W=" << r.balance.global_W
              << " max_cell_W=" << r.balance.max_cell_W << '\n';
    f.temperature = std::move(r.rise);
    for (auto& t : f.temperature) {
        t += r.reference_K;
        require(std::isfinite(t) && t > 0, "invalid absolute temperature");
    }
    save(f, output);
    std::cout << "die_id,peak_K,peak_cell,x_m,y_m,z_m,report_cell,report_K,read_method\n";
    for (auto& [name, die] : f.dies) {
        auto c = f.peak(die);
        std::cout << name << ',' << f.temperature[c] << ',' << c;
        coordinates(f.center(c));
        std::cout << ',' << die.report << ',' << f.temperature[die.report] << ",cell_max\n";
    }
}

std::string file_hex(const std::filesystem::path& path) {
    auto sha = chipcae::io::file_sha256(path);
    require(bool(sha), "binding: unreadable file");
    return sha->hex;
}
// Authority binding: one manifest ties this exact input to its sign-off, its conversion
// report and its material/via sources, and restates the solver-visible content (grid,
// materials, direction flags, every source) so a spliced or substituted input fails.
void verify_binding(const std::filesystem::path& manifest,
                    const char* input,
                    const Frame& f,
                    const Problem& p) {
    std::ifstream file(manifest);
    require(bool(file), "binding: unreadable manifest");
    std::string word;
    require(file >> word && word == "chipcae.solve-binding/1", "binding: header");
    std::map<std::string, std::string> files;
    std::set<std::string> seen;
    std::string input_hex;
    std::size_t sources = 0;
    auto once = [&](const std::string& key) {
        require(seen.insert(key).second, "binding: repeated field");
    };
    std::map<std::string, const NativeSource*> declared;
    for (const auto* list : {&f.native.volumes, &f.native.surfaces})
        for (const auto& s : *list)
            declared.emplace(s.id, &s);
    std::set<std::string> matched, areas, boundaries;
    while (file >> word && word != "end") {
        if (word == "input") {
            once(word);
            require(bool(file >> input_hex), "binding: input");
        } else if (word == "file") {
            std::string role, rel, hex;
            require(bool(file >> role >> rel >> hex), "binding: file");
            std::filesystem::path path(rel);
            require(!path.is_absolute() && rel.find("..") == std::string::npos,
                    "binding: file path must stay beside the manifest");
            require(files.emplace(role, hex).second, "binding: repeated file role");
            require(file_hex(manifest.parent_path() / path) == hex,
                    ("binding: file sha256 mismatch: " + role).c_str());
        } else if (word == "grid") {
            once(word);
            Index n{};
            require(bool(file >> n[0] >> n[1] >> n[2]) && n == f.size, "binding: grid mismatch");
        } else if (word == "materials") {
            once(word);
            std::size_t count = 0;
            require(bool(file >> count) && count == p.materials.size(),
                    "binding: materials mismatch");
        } else if (word == "direction_count") {
            once(word);
            std::size_t count = 0;
            require(bool(file >> count) && count == f.direction_count,
                    "binding: direction_count mismatch");
        } else if (word == "source_area") {
            std::string id;
            double expected = 0;
            require(bool(file >> id >> expected), "binding: source_area");
            auto it = declared.find(id);
            require(it != declared.end() && it->second->face >= 0 && areas.insert(id).second,
                    ("binding: source area id mismatch: " + id).c_str());
            const auto& source = *it->second;
            double actual = 1;
            for (int axis = 0; axis < 3; ++axis)
                if (axis != source.face / 2)
                    actual *= source.region.hi[axis] - source.region.lo[axis];
            // Relative tolerance absorbs rounding of the tangential extents' product (m^2).
            require(std::isfinite(expected) && expected > 0 &&
                        std::abs(actual - expected) <= 1e-12 * std::abs(expected),
                    ("binding: source area mismatch: " + id).c_str());
        } else if (word == "boundary") {
            std::string face, kind;
            require(bool(file >> face >> kind), "binding: boundary");
            std::size_t side = 0;
            while (side < 6 && face != native_faces[side])
                ++side;
            require(side < 6 && boundaries.insert(face).second,
                    ("binding: boundary face invalid or repeated: " + face).c_str());
            require(f.native.explicit6, "binding: explicit six-face boundaries required");
            const auto& actual = f.native.boundaries[side];
            require(kind == actual.kind, ("binding: boundary kind mismatch: " + face).c_str());
            require(kind == "adiabatic" || kind == "convective" || kind == "fixed",
                    ("binding: boundary kind invalid: " + face).c_str());
            if (kind != "adiabatic") {
                double temperature = 0;
                require(bool(file >> temperature) && temperature == actual.temperature_K,
                        ("binding: boundary temperature mismatch: " + face).c_str());
                if (kind == "convective") {
                    double h = 0;
                    require(bool(file >> h) && h == actual.h,
                            ("binding: boundary h mismatch: " + face).c_str());
                }
            }
        } else if (word == "source") {
            std::string id, die, kind, face;
            double watts = 0;
            require(bool(file >> id >> die >> kind >> face >> watts), "binding: source");
            auto it = declared.find(id);
            require(it != declared.end() && matched.insert(id).second,
                    "binding: source set mismatch");
            const auto& s = *it->second;
            const bool volume = s.face < 0;
            require(s.target_die_id == die,
                    ("binding: source mismatch target_die_id: " + id).c_str());
            require(kind == (volume ? "volume" : "surface"),
                    ("binding: source mismatch kind: " + id).c_str());
            require(face == (volume ? "-" : std::string(native_faces[std::size_t(s.face)])),
                    ("binding: source mismatch face: " + id).c_str());
            require(watts == s.region.watts, ("binding: source mismatch watts: " + id).c_str());
            ++sources;
        } else
            require(false, "binding: unknown field");
    }
    require(word == "end" && !(file >> word), "binding: missing end");
    for (const char* key : {"input", "grid", "materials", "direction_count"})
        require(seen.contains(key), "binding: missing field");
    require(files.contains("authority") && files.contains("conversion"),
            "binding: authority and conversion files required");
    require(sources == declared.size(), "binding: source set mismatch");
    require(files.contains("conditions"), "binding: conditions file required");
    require(boundaries.size() == 6, "binding: six boundary faces required");
    require(areas.size() == f.native.surfaces.size(), "binding: all surface source areas required");
    const auto actual = file_hex(input);
    require(actual == input_hex, "binding: input sha256 mismatch");
    std::cerr << "binding=OK input_sha256=" << actual << " authority_sha256=" << files["authority"]
              << " conversion_sha256=" << files["conversion"]
              << " direction_count=" << f.direction_count << " materials=" << p.materials.size()
              << " files=" << files.size() << '\n';
}

void run(const char* input, const char* output, const Options& o, const char* binding = nullptr) {
    Reader in(input);
    auto f = grid(in, o.max_cells);
    auto p = problem(in, f, o.max_cells);
    if (binding) {
        require(f.native.v2, "binding requires chipcae.native-input/2");
        verify_binding(binding, input, f, p);
    }
    if (std::filesystem::exists(output)) {
        require(std::filesystem::is_regular_file(output) &&
                    !std::filesystem::equivalent(input, output),
                "invalid output file");
    }
    run(f, p, output, o);
}

// Exact comparisons are intentional: these are losslessly serialized input settings.
const char* revision(const Frame& a, const Frame& b) {
    if (!a.native.explicit6 || !b.native.explicit6)
        return "LEGACY_INSUFFICIENT";
    for (std::size_t side = 0; side < 6; ++side) {
        const auto& x = a.native.boundaries[side];
        const auto& y = b.native.boundaries[side];
        if (x.kind != y.kind || x.temperature_K != y.temperature_K || x.h != y.h)
            return "BOUNDARY_CHANGED";
    }
    using Identity = std::tuple<std::string, int>;
    auto inventory = [](const Frame& f) {
        std::map<std::string, std::pair<Identity, double>> result;
        auto add = [&](const auto& sources) {
            for (const auto& s : sources)
                result.emplace(s.id,
                               std::make_pair(Identity{s.target_die_id, s.face}, s.region.watts));
        };
        add(f.native.volumes);
        add(f.native.surfaces);
        return result;
    };
    auto x = inventory(a), y = inventory(b);
    if (x.size() != y.size())
        return "SOURCE_SET_CHANGED";
    bool power = false;
    for (const auto& [id, source] : x) {
        auto it = y.find(id);
        if (it == y.end() || it->second.first != source.first)
            return "SOURCE_SET_CHANGED";
        power |= it->second.second != source.second;
    }
    return power ? "POWER_REVISION" : "UNCHANGED";
}

void compare(const Frame& a,
             const Frame& b,
             const std::string& focus,
             double threshold,
             bool allow_mismatch) {
    if (a.direction_count || b.direction_count)
        std::cerr << "WARNING: 方向性未表达、需局部精算或升级 old_direction_count="
                  << a.direction_count << " new_direction_count=" << b.direction_count << '\n';
    // These are input settings serialized losslessly, not computed temperatures.
    if (!a.native.explicit6 && !b.native.explicit6 && a.boundary != b.boundary) {
        std::cerr << std::setprecision(17) << (allow_mismatch ? "WARNING: " : "ERROR: ")
                  << "boundary mismatch (bottom_K ambient_K h) old";
        for (double v : a.boundary)
            std::cerr << ' ' << v;
        std::cerr << " new";
        for (double v : b.boundary)
            std::cerr << ' ' << v;
        std::cerr << '\n';
        require(allow_mismatch, "use --allow-boundary-mismatch to compare different conditions");
    }
    require(a.dies.contains(focus), "unknown focus die");
    require(a.dies.size() == b.dies.size(), "different die sets");
    for (auto& [name, die] : a.dies)
        require(b.dies.contains(name), "missing die id");
    std::cout << "die_id,old_peak_K,old_x_m,old_y_m,old_z_m,old_hot_now_K,old_hot_delta_K,"
                 "new_peak_K,new_x_m,new_y_m,new_z_m,peak_delta_K,old_report_K,report_now_K,"
                 "report_delta_K,affected_neighbor,threshold_K,old_power_W,new_power_W,"
                 "old_direction_count,new_direction_count,revision_class\n";
    const bool same_grid =
        a.axis[0] == b.axis[0] && a.axis[1] == b.axis[1] && a.axis[2] == b.axis[2];
    for (auto& [name, old] : a.dies) {
        auto& current = b.dies.at(name);
        auto c = a.peak(old), d = b.peak(current);
        double peak = a.temperature[c], next = b.temperature[d], report = a.temperature[old.report];
        bool changed = std::abs(next - peak) > threshold;
        bool missing = false;
        auto point = [&](std::size_t id) {
            std::optional<double> t;
            if (same_grid) {
                if (current.contains(a.position(id)))
                    t = b.temperature[id];
            } else {
                auto center = a.center(id);
                auto q = a.position(id);
                for (int axis = 0; axis < 3; ++axis)
                    require(center[axis] > a.axis[axis][q[axis]] &&
                                center[axis] < a.axis[axis][q[axis] + 1],
                            "unrepresentable interior midpoint in cross-grid comparison");
                t = b.sample(current, center);
            }
            if (t) {
                double delta = *t - a.temperature[id];
                std::cout << ',' << *t << ',' << delta;
                changed |= std::abs(delta) > threshold;
            } else {
                missing = true;
                std::cout << ",POINT_MISSING,POINT_MISSING";
            }
        };
        std::cout << name << ',' << peak;
        coordinates(a.center(c));
        point(c);
        std::cout << ',' << next;
        coordinates(b.center(d));
        std::cout << ',' << next - peak << ',' << report;
        point(old.report);
        const char* affected = name == focus ? "0" : missing ? "UNKNOWN" : changed ? "1" : "0";
        std::cout << ',' << affected << ',' << threshold << ',' << a.power_W << ',' << b.power_W
                  << ',' << old.direction_count << ',' << current.direction_count << ','
                  << revision(a, b) << '\n';
    }
}
} // namespace

int main(int argc, char** argv) try {
    std::cout << std::setprecision(17);
    Options o;
    if (argc >= 4 && std::string_view(argv[1]) == "solve") {
        const char* binding = nullptr;
        for (int i = 4; i < argc; ++i) {
            if (std::string_view(argv[i]) == "--max-cells")
                o.max_cells = argument<std::size_t>(i, argc, argv);
            else if (std::string_view(argv[i]) == "--binding") {
                require(!binding && i + 1 < argc, "invalid --binding");
                binding = argv[++i];
            } else if (i == 4)
                o.op = parse_operator(argv[i]);
            else
                throw std::invalid_argument("unknown solve option");
        }
        run(argv[2], argv[3], o, binding);
    } else if (argc >= 5 && std::string_view(argv[1]) == "compare") {
        bool allow = false;
        double threshold = 1e-6;
        for (int i = 5; i < argc; ++i) {
            std::string_view opt(argv[i]);
            if (opt == "--allow-boundary-mismatch")
                allow = true;
            else if (opt == "--threshold-K")
                threshold = argument<double>(i, argc, argv);
            else if (opt == "--max-cells")
                o.max_cells = argument<std::size_t>(i, argc, argv);
            else
                throw std::invalid_argument("unknown compare option");
        }
        require(threshold >= 0, "negative threshold");
        compare(load(argv[2], o.max_cells), load(argv[3], o.max_cells), argv[4], threshold, allow);
    } else
        throw std::invalid_argument(
            "usage: struct_thermal solve input field [stencil|sparse|matrix-free] [--max-cells N] "
            "[--binding manifest]\n"
            "       struct_thermal compare old_field new_field focus_die [--threshold-K K] "
            "[--allow-boundary-mismatch] [--max-cells N]");
    std::cout.flush();
    return std::cout ? 0 : 3;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}
