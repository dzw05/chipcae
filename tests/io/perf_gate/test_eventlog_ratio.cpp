#include "chipcae/io/event_log.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using chipcae::io::Event;
using chipcae::io::EventLogReader;
using chipcae::io::EventLogWriter;
using chipcae::io::Progress;
constexpr std::uint64_t records = 100000;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}
bool gate_exceeds(double ratio, double limit) {
    return !std::isfinite(ratio) || ratio > limit;
}
void check_gate() {
    require(gate_exceeds(7.01, 7.0), "gate must reject 7.01 > 7.0");
    require(!gate_exceeds(7.0, 7.0), "gate must accept equality");
    require(!gate_exceeds(0.5, 3.5), "gate must accept 0.5 <= 3.5");
    require(gate_exceeds(std::numeric_limits<double>::quiet_NaN(), 3.5), "gate must reject NaN");
}
class TempDir {
public:
    TempDir() {
        std::random_device random;
        for (int attempt = 0; attempt < 100; ++attempt) {
            auto candidate =
                fs::temp_directory_path() / ("chipcae-iopg-eventlog-" + std::to_string(random()) +
                                             "-" + std::to_string(random()));
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("cannot create unique temporary directory");
    }
    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    fs::path path;
};
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
double median(std::array<double, 6> samples) {
    std::sort(samples.begin(), samples.end());
    return (samples[2] + samples[3]) / 2.0;
}
void append(const fs::path& path) {
    // Include writer construction, event construction, close and destruction.
    EventLogWriter writer(path);
    for (std::uint64_t i = 0; i < records; ++i) {
        Event event;
        event.seq = i;
        event.wall_time_unix_ns = static_cast<std::int64_t>(1000 * i);
        event.payload = Progress{i,
                                 0.5 * static_cast<double>(i),
                                 0.5,
                                 static_cast<double>(i) / static_cast<double>(records),
                                 "w" + std::to_string(i)};
        writer.append(event);
    }
    writer.close();
}
std::uint64_t scan(const EventLogReader& reader) {
    std::uint64_t count = 0;
    reader.for_each(0, nullptr, [&](const Event&) {
        ++count;
        return true;
    });
    return count;
}
void check_fixture(const EventLogReader& reader) {
    std::uint64_t index = 0;
    reader.for_each(0, nullptr, [&](const Event& event) {
        require(event.seq == index, "fixture sequence must start at zero and increase by one");
        require(event.wall_time_unix_ns == static_cast<std::int64_t>(1000 * index),
                "fixture wall time mismatch");
        const auto& progress = std::get<Progress>(event.payload);
        require(progress.window == index && progress.message == "w" + std::to_string(index),
                "fixture progress index mismatch");
        require(std::abs(progress.time - 0.5 * static_cast<double>(index)) <= 1e-12 &&
                    std::abs(progress.dt - 0.5) <= 1e-12 &&
                    std::abs(progress.fraction -
                             static_cast<double>(index) / static_cast<double>(records)) <= 1e-12,
                "fixture progress values mismatch");
        ++index;
        return true;
    });
    require(index == records, "correctness scan count != N");
}
void raw_append(const fs::path& path, std::uintmax_t bytes, const std::vector<char>& block) {
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(path, std::ios::binary | std::ios::trunc);
    for (std::uint64_t i = 0; i < records; ++i) {
        const auto size = bytes / records + (i < bytes % records ? 1 : 0);
        out.write(block.data(), static_cast<std::streamsize>(size));
        out.flush();
    }
    out.close();
}
} // namespace

int main() {
    try {
        check_gate();
        TempDir temp;
        const auto correctness = temp.path / "correctness.log";
        append(correctness);
        check_fixture(EventLogReader(correctness));
        fs::remove(correctness);
        std::array<double, 6> appends{}, raw_appends{}, scans{};
        for (std::size_t round = 0; round < 7; ++round) {
            const auto path = temp.path / ("round-" + std::to_string(round) + ".log");
            auto start = Clock::now();
            append(path);
            const auto append_seconds = elapsed(start);
            const auto bytes = fs::file_size(path);
            const auto block_size = bytes / records + 1;
            require(block_size <= static_cast<std::uintmax_t>(
                                      std::numeric_limits<std::streamsize>::max()) &&
                        block_size <= std::numeric_limits<std::size_t>::max(),
                    "reference block too large");
            const std::vector<char> block(static_cast<std::size_t>(block_size), 'x');
            const auto raw = temp.path / ("raw-" + std::to_string(round) + ".bin");
            start = Clock::now();
            raw_append(raw, bytes, block);
            const auto raw_seconds = elapsed(start);
            require(fs::file_size(raw) == bytes, "reference must write exactly B bytes");
            EventLogReader reader(path);
            start = Clock::now();
            const auto count = scan(reader);
            const auto scan_seconds = elapsed(start);
            require(count == records, "timed scan count != N");
            if (round > 0) {
                appends[round - 1] = append_seconds;
                raw_appends[round - 1] = raw_seconds;
                scans[round - 1] = scan_seconds;
            }
            fs::remove(path);
            fs::remove(raw);
        }
        const auto append_seconds = median(appends);
        const auto raw_seconds = median(raw_appends);
        const auto scan_seconds = median(scans);
        const auto append_ratio = append_seconds / raw_seconds;
        const auto scan_over_append = scan_seconds / append_seconds;
        std::cout << std::setprecision(9) << "{\"append_ratio\":" << append_ratio
                  << ",\"scan_over_append\":" << scan_over_append << "}" << std::endl;
        std::cerr << "medians (seconds): append=" << append_seconds << " raw_append=" << raw_seconds
                  << " scan=" << scan_seconds << '\n';
        require(raw_seconds >= 0.001, "N=100000: raw-append median below 1 ms; increase N");
        require(!gate_exceeds(append_ratio, 5.0),
                "append_ratio=" + std::to_string(append_ratio) + " exceeds 5.0");
        require(!gate_exceeds(scan_over_append, 1.0),
                "scan_over_append=" + std::to_string(scan_over_append) + " exceeds 1.0");
    } catch (const std::exception& error) {
        std::cerr << "FAIL iopg_eventlog_ratio: " << error.what() << '\n';
        return 1;
    }
}
