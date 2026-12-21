#include <algorithm>
#include <chipcae/io/screen_receipt/codec.hpp>
#include <chrono>
#include <fstream>
#include <queue>
#include <sys/resource.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif
namespace chipcae::io::screen_receipt {
namespace {
bool less_record(const Json& a, const Json& b) {
    if (a.at("temperature_C") != b.at("temperature_C"))
        return a.at("temperature_C") > b.at("temperature_C");
    for (const char* k : {"die_id", "xyz_um", "material_side", "cv_id"})
        if (a.at(k) != b.at(k))
            return a.at(k) < b.at(k);
    return canonical(a) < canonical(b);
}
struct Temporary {
    std::filesystem::path path;
    explicit Temporary(const std::filesystem::path& base) {
        std::string name = base.string() + ".XXXXXX";
        std::vector<char> buffer(name.begin(), name.end());
        buffer.push_back(0);
        int fd = mkstemp(buffer.data());
        if (fd < 0)
            throw std::runtime_error("exclusive sort temporary failed");
        path = buffer.data();
        if (close(fd) < 0) {
            std::filesystem::remove(path);
            throw std::runtime_error("sort temporary close failed");
        }
    }
    ~Temporary() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};
void checked_close(std::ofstream& out) {
    out.flush();
    if (!out)
        throw std::runtime_error("sort flush failed");
    out.close();
    if (!out)
        throw std::runtime_error("sort close failed");
}
// Bound storage before parsing, including hostile JSONL without a newline.
bool read_record(std::istream& input, std::string& line, std::size_t limit) {
    line.clear();
    char c;
    while (input.get(c)) {
        if (c == '\n')
            return true;
        if (line.size() == limit)
            throw CodecError({"INPUT_INVALID", "json", "/", "JSON byte limit exceeded"});
        line.push_back(c);
    }
    if (!input.eof())
        throw std::runtime_error("sort record read failed");
    return !line.empty();
}
struct Head {
    Json record;
    std::size_t run;
};
struct Compare {
    bool operator()(const Head& a, const Head& b) const { return less_record(b.record, a.record); }
};
} // namespace
Json stream_sort(const std::filesystem::path& source,
                 const std::filesystem::path& destination,
                 std::size_t run_records,
                 const Limits& limits) {
    const auto start = std::chrono::steady_clock::now();
    if (run_records == 0 || run_records > limits.merge_records)
        throw std::runtime_error("merge run limit");
    std::ifstream input(source);
    if (!input)
        throw std::runtime_error("sort source open failed");
    std::vector<std::unique_ptr<Temporary>> runs;
    std::vector<Json> rows;
    std::string line;
    std::size_t count = 0;
    auto flush = [&] {
        std::sort(rows.begin(), rows.end(), less_record);
        auto file = std::make_unique<Temporary>(destination);
        std::ofstream out(file->path);
        for (const auto& row : rows)
            out << row.to_string() << '\n';
        checked_close(out);
        runs.push_back(std::move(file));
        rows.clear();
    };
    while (read_record(input, line, limits.json_bytes)) {
        rows.push_back(parse_json(line, limits));
        ++count;
        if (rows.size() == run_records)
            flush();
    }
    if (!input.eof())
        throw std::runtime_error("sort source read failed");
    if (!rows.empty())
        flush();
    // Bounded fan-in keeps descriptor use and merge-head memory independent of input length.
    while (runs.size() > 1) {
        std::vector<std::unique_ptr<Temporary>> next;
        for (std::size_t begin = 0; begin < runs.size(); begin += 32) {
            const auto end = std::min(begin + 32, runs.size());
            std::vector<std::ifstream> streams;
            std::priority_queue<Head, std::vector<Head>, Compare> heads;
            for (std::size_t i = begin; i < end; ++i) {
                streams.emplace_back(runs[i]->path);
                if (!streams.back())
                    throw std::runtime_error("merge run open failed");
                if (read_record(streams.back(), line, limits.json_bytes))
                    heads.push({parse_json(line, limits), i - begin});
            }
            auto file = std::make_unique<Temporary>(destination);
            std::ofstream out(file->path);
            while (!heads.empty()) {
                auto top = heads.top();
                heads.pop();
                out << top.record.to_string() << '\n';
                auto& stream = streams[top.run];
                if (read_record(stream, line, limits.json_bytes))
                    heads.push({parse_json(line, limits), top.run});
                else if (!stream.eof())
                    throw std::runtime_error("merge run read failed");
            }
            checked_close(out);
            next.push_back(std::move(file));
        }
        runs = std::move(next);
    }
    if (runs.empty()) {
        runs.push_back(std::make_unique<Temporary>(destination));
    }
    // link is an atomic no-replace installation on POSIX, including macOS.
    if (link(runs.front()->path.c_str(), destination.c_str()) < 0)
        throw std::runtime_error("sort destination exists or install failed");
    struct rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) < 0)
        throw std::runtime_error("RSS query failed");
#ifdef __APPLE__
    const auto peak = static_cast<std::uint64_t>(usage.ru_maxrss);
#else
    const auto peak = static_cast<std::uint64_t>(usage.ru_maxrss) * 1024;
#endif
    // End RSS is reported only when measured; a high-water mark is not an end measurement.
    std::uint64_t end_rss = 0;
#ifdef __APPLE__
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t size = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(
            mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &size) !=
        KERN_SUCCESS)
        throw std::runtime_error("end RSS query failed");
    end_rss = info.resident_size;
#elif defined(__linux__)
    std::ifstream statm("/proc/self/statm");
    std::uint64_t pages = 0, resident = 0;
    if (statm >> pages >> resident)
        end_rss = resident * static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE));
#endif
    return Json{jsoncons::json_object_arg,
                {{"candidate_count", count},
                 {"probe_count", count},
                 {"whole_process_peak_rss_bytes", peak},
                 {"end_rss_bytes", end_rss},
                 {"exchange_bytes",
                  std::filesystem::file_size(source) + std::filesystem::file_size(destination)},
                 {"sort_wall_s",
                  std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()},
                 {"failure_cost_s", 0.}}};
}
} // namespace chipcae::io::screen_receipt
