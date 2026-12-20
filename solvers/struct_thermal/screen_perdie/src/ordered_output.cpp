#include "detail.hpp"

#include <bit>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <openssl/evp.h>
#include <random>
#include <type_traits>

namespace chipcae::solvers::struct_thermal::screen_perdie::v1::detail {
namespace {
using Path = std::filesystem::path;

[[noreturn]] void io_error(std::string reason) {
    throw Error{"PERSISTENCE_FAILED", "/output", std::move(reason)};
}
struct Workspace {
    Path dir;
    explicit Workspace(const Path& root)
        : dir(root / ("perdie-" + std::to_string(std::random_device{}()))) {
        if (!std::filesystem::create_directory(dir))
            io_error("unable to create unique scratch directory");
    }
    Workspace(const Workspace&) = delete;
    ~Workspace() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};
std::ofstream create(const Path& path) {
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary);
    return out;
}
class Reader {
    std::ifstream file;
    Id remaining = 0;

public:
    Id cv = 0;
    explicit Reader(const Path& path) {
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.open(path, std::ios::binary);
    }
    void start(Id first, Id count) {
        remaining = count;
        if (count) {
            file.seekg(static_cast<std::streamoff>(first * sizeof(Id)));
            read();
        }
    }
    bool ready() const { return remaining != 0; }
    void read() { file.read(reinterpret_cast<char*>(&cv), sizeof cv); }
    void pop() {
        if (--remaining)
            read();
    }
};

// Runs contain array indices only. Two independent readers merge adjacent runs
// into the alternate file, so the number of open files and buffers is fixed.
template <class Include, class Less, class Emit>
void ordered(Id length, const OutputOptions& options, Include include, Less less, Emit emit) {
    const Id limit = std::min({options.chunk, length, Id{65536}});
    std::vector<Id> run;
    run.reserve(limit);
    Id count = 0;
    std::optional<Workspace> work;
    std::ofstream file;
    auto flush = [&] {
        std::ranges::sort(run, less);
        file.write(reinterpret_cast<const char*>(run.data()),
                   static_cast<std::streamsize>(run.size() * sizeof(Id)));
        run.clear();
    };
    for (Id c = 0; c < length; ++c) {
        if (!include(c))
            continue;
        if (run.size() == limit) {
            if (!work) {
                work.emplace(options.scratch);
                file = create(work->dir / "a");
            }
            flush();
        }
        run.push_back(c);
        ++count;
    }
    if (!work) {
        std::ranges::sort(run, less);
        for (Id c : run)
            emit(c);
        return;
    }
    flush();
    file.close();
    Path input = work->dir / "a", output = work->dir / "b";
    for (Id width = limit; width < count; width *= 2) {
        Reader left(input), right(input);
        bool final = width * 2 >= count;
        if (!final)
            file = create(output);
        for (Id start = 0; start < count; start += 2 * width) {
            const Id mid = std::min(start + width, count), end = std::min(mid + width, count);
            left.start(start, mid - start);
            right.start(mid, end - mid);
            while (left.ready() || right.ready()) {
                auto& next =
                    (!right.ready() || (left.ready() && less(left.cv, right.cv))) ? left : right;
                if (final)
                    emit(next.cv);
                else
                    file.write(reinterpret_cast<const char*>(&next.cv), sizeof next.cv);
                next.pop();
            }
        }
        if (!final)
            file.close();
        std::swap(input, output);
    }
}

std::string fingerprint(const Field& f) {
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(),
                                                                    EVP_MD_CTX_free);
    if (!context || EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1)
        io_error("SHA-256 initialization");
    std::array<unsigned char, 8192> bytes;
    Id n = 0;
    for (const Part& p : f.parts) {
        auto bits = std::bit_cast<std::uint64_t>(f.temperature[p.cv_id]);
        for (unsigned shift = 0; shift < 64; shift += 8)
            bytes[n++] = static_cast<unsigned char>(bits >> shift);
        if (n == bytes.size()) {
            if (EVP_DigestUpdate(context.get(), bytes.data(), n) != 1)
                io_error("SHA-256 field block");
            n = 0;
        }
    }
    unsigned size = 0;
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest;
    if (EVP_DigestUpdate(context.get(), bytes.data(), n) != 1 ||
        EVP_DigestFinal_ex(context.get(), digest.data(), &size) != 1 || size != 32)
        io_error("SHA-256 field digest");
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (unsigned i = 0; i < size; ++i) {
        result += hex[digest[i] >> 4];
        result += hex[digest[i] & 15];
    }
    return result;
}

struct Coverage {
    bool ambiguous = false, requested = false;
    Id missing = 0;
};
using CoverageByDie = std::map<std::string_view, Coverage>;

class Writer {
    std::ostream& out;

public:
    explicit Writer(std::ostream& output) : out(output) {}
    void check() {
        out.flush();
        if (!out)
            io_error("short write");
    }
    void string(std::string_view s) {
        constexpr char hex[] = "0123456789abcdef";
        out.put('"');
        for (unsigned char c : s) {
            if (c < 32)
                out << "\\u00" << hex[c >> 4] << hex[c & 15];
            else {
                if (c == '"' || c == '\\')
                    out.put('\\');
                out.put(static_cast<char>(c));
            }
        }
        out.put('"');
    }
    template <class T>
    void number(T value) {
        if constexpr (std::is_floating_point_v<T>) {
            if (!std::isfinite(value))
                invalid("/output", "nonfinite number");
            if (value == 0 && std::signbit(value)) {
                out << "-0.0";
                return;
            }
        }
        char buffer[64];
        auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, value);
        if (error != std::errc{})
            io_error("number formatting");
        out.write(buffer, end - buffer);
    }
    void xyz(const XYZ& p) {
        out << '[';
        number(p[0]);
        out << ',';
        number(p[1]);
        out << ',';
        number(p[2]);
        out << ']';
    }
    void identity(std::string_view die, std::string_view side) {
        out << R"("die_id":)";
        string(die);
        out << R"(,"material_side":)";
        string(side);
        out << R"(,"read_method":"cv-cell/1")";
    }
    void point(std::string_view die,
               std::string_view side,
               const XYZ& um,
               Id cv,
               std::span<const Id> parts,
               double temperature,
               double rise) {
        out << '{';
        identity(die, side);
        out << R"(,"xyz_um":)";
        xyz(um);
        out << R"(,"cv_id":)";
        number(cv);
        out << R"(,"parts":[)";
        bool first = true;
        for (Id e : parts) {
            if (!first)
                out << ',';
            first = false;
            number(e);
        }
        out << R"(],"temperature_C":)";
        number(temperature);
        out << R"(,"rise_ambient_K":)";
        number(rise);
        out << '}';
    }
    void cell(const Field& f, const Die& d, const Candidate& p) {
        double c = f.temperature[p.cv] - 273.15;
        point(d.source->die,
              d.region->side,
              scale(p.xyz_m, 1e6),
              p.cv,
              support(f, p.cv),
              c,
              c - f.ambient_C);
    }
    void risks(const Die& d) {
        out << R"(["UNVERIFIED")";
        if (d.fallback)
            out << R"(,"CV centroid outside support, used first part centroid")";
        out << ']';
    }
    void row(const Field& f, const Die& d, const OutputOptions& options) {
        const auto& peak = *d.peak.best;
        double peak_C = f.temperature[peak.cv] - 273.15, mean_C = d.mean_K - 273.15;
        out << '{';
        identity(d.source->die, d.region->side);
        out << R"(,"native_region_id":)";
        number(d.region->id);
        out << R"(,"power_W":)";
        number(d.source->input_W);
        out << R"(,"integrated_power_W":)";
        number(d.watts);
        out << R"(,"volume_m3":)";
        number(d.volume);
        out << R"(,"peak_C":)";
        number(peak_C);
        out << R"(,"mean_C":)";
        number(mean_C);
        out << R"(,"peak_rise_ambient_K":)";
        number(peak_C - f.ambient_C);
        out << R"(,"mean_rise_ambient_K":)";
        number(mean_C - f.ambient_C);
        out << R"(,"peak_xyz_um":)";
        xyz(scale(peak.xyz_m, 1e6));
        out << R"(,"candidates":[)";
        bool first = true;
        ordered(
            f.region.size(),
            options,
            [&](Id c) { return f.region[c] == d.region->id; },
            [&](Id a, Id b) { return precedes(f, candidate(f, a), candidate(f, b)); },
            [&](Id c) {
                if (!first)
                    out << ',';
                first = false;
                cell(f, d, candidate(f, c));
                if (!out)
                    io_error("candidate write");
            });
        out << R"(],"outside_spot":{"volume_m3":)";
        number(d.outside_volume);
        out << R"(,"peak":)";
        if (d.outside.best) {
            cell(f, d, *d.outside.best);
            out << R"(,"reason":null)";
        } else
            out << R"(null,"reason":"active spots cover the entire die")";
        out << R"(},"missing":[],"risks":)";
        risks(d);
        out << '}';
    }
    void missing(const Error& e) {
        out << R"({"field":)";
        string(e.field);
        out << R"(,"code":)";
        string(e.code);
        out << R"(,"reason":)";
        string(e.reason);
        out << '}';
    }
    void begin_probe(const Key& k) {
        out << R"({"key":{"source_result_id":)";
        string(k.result);
        out << ',';
        identity(k.die, k.side);
        out << R"(,"frame":)";
        string(k.frame);
        out << R"(,"xyz_um":)";
        xyz(k.xyz_um);
        out << R"(},"origins":[)";
    }
    void end_probe(const Key& k, const Reading& p) {
        out << R"(],"point":)";
        if (p.missing)
            out << "null";
        else
            point(k.die, p.side, p.xyz_um, p.cv, p.parts, p.temperature_C, p.rise);
        out << R"(,"missing":[)";
        if (p.missing)
            missing(*p.missing);
        out << "]}";
        if (!out)
            io_error("probe write");
    }
    CoverageByDie probes(const ProbePlan& plan, const OutputOptions& options) {
        CoverageByDie coverage;
        if (plan.dies)
            for (const auto& d : *plan.dies)
                coverage.emplace(d.source->die, Coverage{});
        out << R"("probes":[)";
        const Key* key = nullptr;
        std::optional<Id> match;
        std::string_view origin;
        Id row = 0;
        auto finish = [&] {
            if (origin.empty())
                return;
            auto p = plan.read(*key, match, row++);
            end_probe(*key, p);
            if (auto it = coverage.find(key->die); it != coverage.end()) {
                it->second.requested = true;
                it->second.ambiguous |= p.parts.size() > 1;
                if (p.missing)
                    ++it->second.missing;
            }
        };
        ordered(
            plan.size(),
            options,
            [](Id) { return true; },
            [&](Id a, Id b) { return plan.less(a, b); },
            [&](Id i) {
                if (!key || *key != plan.key(i)) {
                    finish();
                    key = &plan.key(i);
                    origin = {};
                    match.reset();
                }
                if (i >= plan.requests.size()) {
                    if (match)
                        invalid(plan.field ? "/correspondence" : "/saved", "duplicate point key");
                    match = i - plan.requests.size();
                    return;
                }
                const auto& next = plan.requests[i].origin;
                if (next == origin)
                    return;
                if (origin.empty()) {
                    if (row)
                        out << ',';
                    begin_probe(*key);
                } else
                    out << ',';
                origin = next;
                string(origin);
            });
        finish();
        out << ']';
        return coverage;
    }
    void
    evidence(const Field& f, const Dies& dies, const CoverageByDie& coverage, bool include_dies) {
        out << R"("evidence":{"field_sha256":)";
        string(fingerprint(f));
        out << R"(,"metrics":[)";
        bool first = true;
        for (const auto& d : dies) {
            const auto& stats = coverage.at(d.source->die);
            for (std::string_view metric : {"die_peak", "hotspot", "probe"}) {
                const bool probe = metric == "probe";
                if (probe ? !stats.requested : !include_dies)
                    continue;
                if (!first)
                    out << ',';
                first = false;
                bool ambiguous =
                    probe ? stats.ambiguous : (metric == "die_peak" ? d.peak.tied : d.outside.tied);
                out << R"({"die_id":)";
                string(d.source->die);
                out << R"(,"metric":)";
                string(metric);
                out << R"(,"source":)";
                string(f.method);
                out << R"(,"position_ambiguous":)" << (ambiguous ? "true" : "false");
                out << R"(,"risks":)";
                risks(d);
                out << R"(,"missing":[)";
                if (probe && stats.missing)
                    missing({"POINT_MISSING",
                             "/probes",
                             std::to_string(stats.missing) + " unavailable points for this die"});
                out << R"(],"coverage":)";
                if (probe)
                    string(stats.missing ? "missing points" : "all requested points");
                else if (metric == "die_peak")
                    string("whole die");
                else
                    string(d.outside.best ? "outside spot union" : "fully covered");
                out << R"(,"next_action":"independent verification and method signatures required"})";
            }
        }
        out << "]}";
    }
};
} // namespace

void write_report(std::ostream& out,
                  const ProbePlan& plan,
                  const OutputOptions& options,
                  bool include_dies) {
    if (!options.chunk)
        invalid("/chunk", "zero run length");
    plan.check();
    Writer writer(out);
    out << '{';
    if (include_dies) {
        out << R"("dies":[)";
        for (Id i = 0; i < plan.dies->size(); ++i) {
            if (i)
                out << ',';
            writer.row(*plan.field, (*plan.dies)[i], options);
        }
        out << "],";
    }
    auto stats = writer.probes(plan, options);
    if (plan.field) {
        out << ',';
        writer.evidence(*plan.field, *plan.dies, stats, include_dies);
    }
    out << '}';
    writer.check();
}
} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1::detail
