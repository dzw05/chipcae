#include "chipcae/io/event_log.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {
using namespace chipcae::io;
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
using Clock = std::chrono::steady_clock;
constexpr std::array<std::uint8_t, 8> magic{'C', 'A', 'E', 'L', 'O', 'G', '1', 0};

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

struct TempDir {
    fs::path path;
    TempDir() {
        const auto stamp = Clock::now().time_since_epoch().count();
        for (unsigned i = 0; i < 1000; ++i) {
            const auto candidate = fs::temp_directory_path() /
                                   ("evcrc-" + std::to_string(stamp) + "-" + std::to_string(i));
            if (fs::create_directory(candidate)) {
                path = candidate;
                return;
            }
        }
        throw std::runtime_error("cannot create unique CRC test directory");
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

// Independent reflected bitwise definition: a wrong polynomial, table order,
// block boundary, or final XOR in production must disagree with this oracle.
std::uint32_t oracle(std::span<const std::uint8_t> body) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const auto byte : body) {
        crc ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
    }
    return crc ^ 0xFFFFFFFFu;
}

struct Random {
    std::uint32_t state{0x5A17C9E3u};
    std::uint32_t next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
};

Bytes load(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "cannot open fixture " + path.string());
    Bytes bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    require(!in.bad(), "cannot read fixture " + path.string());
    return bytes;
}

void save(const fs::path& path, const Bytes& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    out.close();
    require(bool(out), "cannot write fixture " + path.string());
}

void put_le32(Bytes& bytes, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

std::uint32_t le32(std::span<const std::uint8_t> bytes) {
    require(bytes.size() >= 4, "incomplete le32 framing field");
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) |
           (static_cast<std::uint32_t>(bytes[2]) << 16) |
           (static_cast<std::uint32_t>(bytes[3]) << 24);
}

void raw_record(const fs::path& path, const Bytes& body, std::uint32_t crc) {
    require(body.size() <= std::numeric_limits<std::uint32_t>::max(), "raw body too large");
    Bytes bytes(magic.begin(), magic.end());
    put_le32(bytes, static_cast<std::uint32_t>(body.size()));
    put_le32(bytes, crc);
    bytes.insert(bytes.end(), body.begin(), body.end());
    save(path, bytes);
}

struct RawRecord {
    std::span<const std::uint8_t> body;
    std::uint32_t crc;
};

// Inspect framing only. All payload decoding goes through EventLogReader.
std::vector<RawRecord> records(const Bytes& bytes) {
    const std::span<const std::uint8_t> data(bytes);
    std::vector<RawRecord> result;
    std::size_t offset = 0;
    while (offset < data.size()) {
        const auto context = "record " + std::to_string(result.size());
        require(data.size() - offset >= 16, context + ": incomplete header");
        require(std::equal(magic.begin(), magic.end(), data.subspan(offset, 8).begin()),
                context + ": invalid magic");
        const auto length = le32(data.subspan(offset + 8, 4));
        const auto crc = le32(data.subspan(offset + 12, 4));
        offset += 16;
        require(length <= data.size() - offset, context + ": incomplete body");
        result.push_back({data.subspan(offset, length), crc});
        offset += length;
    }
    require(offset == data.size(), "raw parsing did not end at EOF");
    return result;
}

void write_events(const fs::path& path, const std::vector<Event>& events) {
    EventLogWriter writer(path);
    for (const auto& event : events)
        writer.append(event);
    writer.close();
}

std::vector<std::string> entries(const fs::path& path) {
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(path))
        names.push_back(entry.path().filename().string());
    std::sort(names.begin(), names.end());
    return names;
}

void near(double actual, double expected, const std::string& context) {
    // Absolute + relative tolerance; all integer, string and CRC fields are exact.
    require(std::abs(actual - expected) <= 1e-10 + 5.5e-6 * std::abs(expected), context);
}

void same_event(const Event& actual, const Event& expected, const std::string& context) {
    require(actual.seq == expected.seq, context + ": seq/order");
    require(actual.wall_time_unix_ns == expected.wall_time_unix_ns, context + ": timestamp");
    require(actual.payload.index() == expected.payload.index(), context + ": kind");
    std::visit(
        [&](const auto& want) {
            using T = std::decay_t<decltype(want)>;
            const auto& got = std::get<T>(actual.payload);
            if constexpr (std::is_same_v<T, State>) {
                require(got.value == want.value && got.window == want.window, context + ": State");
                near(got.time, want.time, context + ": State time");
            } else if constexpr (std::is_same_v<T, Progress>) {
                require(got.window == want.window && got.message == want.message,
                        context + ": Progress");
                near(got.time, want.time, context + ": Progress time");
                near(got.dt, want.dt, context + ": Progress dt");
                near(got.fraction, want.fraction, context + ": Progress fraction");
            } else if constexpr (std::is_same_v<T, OutputAvailable>) {
                require(got.window == want.window && got.path == want.path &&
                            got.checksum == want.checksum,
                        context + ": OutputAvailable");
                near(got.time, want.time, context + ": OutputAvailable time");
            } else if constexpr (std::is_same_v<T, ResidualBatch>) {
                require(got.window == want.window &&
                            got.dropped_intermediate == want.dropped_intermediate &&
                            got.points.size() == want.points.size(),
                        context + ": ResidualBatch");
                near(got.time, want.time, context + ": ResidualBatch time");
                for (std::size_t i = 0; i < want.points.size(); ++i) {
                    const auto& a = got.points[i];
                    const auto& b = want.points[i];
                    require(a.solver == b.solver && a.field == b.field &&
                                a.iteration == b.iteration && a.flags == b.flags &&
                                a.linear_iterations == b.linear_iterations &&
                                a.window_iterations == b.window_iterations,
                            context + ": ResidualBatch point " + std::to_string(i));
                    near(a.norm, b.norm, context + ": ResidualBatch norm " + std::to_string(i));
                }
            } else if constexpr (std::is_same_v<T, KernelExit>) {
                require(got == want, context + ": KernelExit");
            } else {
                throw std::runtime_error(context + ": unsupported fixture payload");
            }
        },
        expected.payload);
}

void check_mixed(const fs::path& path,
                 const std::vector<Event>& expected,
                 const KernelExit& latest,
                 const std::string& context) {
    EventLogReader reader(path);
    const auto actual = reader.read_from(0);
    require(actual.size() == expected.size(), context + ": event count");
    for (std::size_t i = 0; i < expected.size(); ++i)
        same_event(actual[i], expected[i], context + " event " + std::to_string(i));
    require(reader.last_kernel_exit() == std::optional<KernelExit>(latest),
            context + ": latest KernelExit");
}

void writer_accuracy_and_recovery(const fs::path& directory) {
    const auto path = directory / "mixed.bin";
    std::vector<Event> events;
    std::vector<std::size_t> lengths;
    const auto add = [&](EventPayload payload, std::size_t length) {
        const auto i = events.size();
        events.push_back({static_cast<std::uint64_t>(i + 1),
                          -123456789 + static_cast<std::int64_t>(i) * 1000000000LL,
                          std::move(payload)});
        lengths.push_back(length);
    };
    add(State{State::Value::starting, 7, 0.125}, 34);
    for (std::size_t n = 0; n <= 15; ++n) {
        std::string message(n, '\0');
        for (std::size_t i = 0; i < n; ++i)
            message[i] = static_cast<char>((i * 37) & 255u);
        add(Progress{n, 0.1 * static_cast<double>(n), 0.025, 0.375, message}, 53 + n);
    }
    ResidualBatch batch{13, 1.25, {}, 3};
    batch.points.push_back({"petsc_ksp", "T", 4, 1e-9, 2, 8, 9});
    batch.points.push_back({"newton", "u", 5, 0.125, 4, 10, 11});
    add(batch, 41 + (32 + 9 + 1) + (32 + 6 + 1));
    add(OutputAvailable{13, 1.25, "out/mixed.vtkhdf", std::string(64, 'b')}, 41 + 16 + 64);
    add(KernelExit{2, 12, "earlier exit"}, 33 + 12);
    const KernelExit latest{0, 13, "completed"};
    add(latest, 33 + 9);
    add(Progress{14, 1.5, 0.25, 1.0, std::string(70000 - 53, 'x')}, 70000);
    write_events(path, events);

    const auto bytes = load(path);
    const auto raw = records(bytes);
    require(raw.size() == lengths.size(), "A1: raw record count");
    std::array<bool, 8> residues{};
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const auto context = "A1 record " + std::to_string(i);
        require(raw[i].body.size() == lengths[i], context + ": body length");
        require(raw[i].crc == oracle(raw[i].body), context + ": stored le32 CRC");
        residues[raw[i].body.size() % 8] = true;
    }
    require(std::all_of(residues.begin(), residues.end(), [](bool seen) { return seen; }),
            "A1: body lengths must cover residues 0..7");
    std::cout << "PASS A1: writer framing and oracle CRC\n";

    check_mixed(path, events, latest, "A4 before recovery");
    const auto names = entries(directory);
    const auto size = fs::file_size(path);
    {
        EventLogWriter writer(path);
        writer.close();
    }
    require(load(path) == bytes, "A4: recovery changed bytes");
    require(fs::file_size(path) == size, "A4: recovery changed size");
    require(entries(directory) == names, "A4: recovery changed directory entries");
    for (const auto& name : entries(directory))
        require(name.find(".corrupt-") == std::string::npos, "A4: unexpected corrupt backup");
    check_mixed(path, events, latest, "A4 after recovery");
    std::cout << "PASS A4: mixed log payloads and unchanged recovery\n";
}

void accepted_crc(const fs::path& path,
                  const Bytes& body,
                  std::uint32_t crc,
                  std::string_view error,
                  const std::string& context) {
    raw_record(path, body, crc);
    try {
        (void)EventLogReader(path).read_from(0);
    } catch (const std::runtime_error& e) {
        require(std::string_view(e.what()).find(error) != std::string_view::npos,
                context + ": wrong decode error: " + e.what());
        return;
    } catch (const std::exception& e) {
        throw std::runtime_error(context + ": wrong exception: " + e.what());
    }
    throw std::runtime_error(context + ": matching CRC did not reach decode error");
}

void rejected_crc(const fs::path& path,
                  const Bytes& body,
                  std::uint32_t crc,
                  const std::string& context) {
    raw_record(path, body, crc);
    std::vector<Event> actual;
    try {
        actual = EventLogReader(path).read_from(0);
    } catch (const std::exception& e) {
        throw std::runtime_error(context + ": CRC mismatch threw: " + e.what());
    }
    require(actual.empty(), context + ": CRC mismatch returned events");
}

void reader_accuracy(const fs::path& directory) {
    const auto path = directory / "raw.bin";
    const Bytes standard{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    require(oracle(standard) == 0xCBF43926u, "A3 L=9 standard vector: oracle CRC");
    require(oracle({}) == 0u, "A3 L=0 empty vector: oracle CRC");
    accepted_crc(path, standard, 0xCBF43926u, "truncated event record", "A3 L=9 matching CRC");
    rejected_crc(path, standard, 0xCBF43927u, "A3 L=9 CRC bit flip");
    std::cout << "PASS A3: standard and empty CRC vectors\n";

    std::vector<std::size_t> lengths;
    for (std::size_t length = 0; length <= 1030; ++length)
        lengths.push_back(length);
    for (const std::size_t length : {4096u, 4097u, 65535u, 65537u, 1048579u})
        lengths.push_back(length);
    require(lengths.size() == 1036, "A2: length coverage");
    Random random;
    for (const auto length : lengths) {
        Bytes body(length);
        for (auto& byte : body)
            byte = static_cast<std::uint8_t>(random.next());
        if (length >= 17)
            body[16] = 0xFF;
        const auto crc = oracle(body);
        const auto context = "A2 L=" + std::to_string(length);
        accepted_crc(path,
                     body,
                     crc,
                     length <= 16 ? "truncated event record" : "unknown event payload kind",
                     context + " matching CRC");
        const auto bit = random.next() % 32u;
        rejected_crc(path, body, crc ^ (1u << bit), context + " CRC bit " + std::to_string(bit));
        if (length == 1030 || length == 1048579) {
            for (const auto index : {std::size_t{0}, length - 1}) {
                const auto mask = static_cast<std::uint8_t>(1u << (random.next() % 8u));
                body[index] ^= mask;
                rejected_crc(path,
                             body,
                             crc,
                             context + (index == 0 ? " first body byte bit flip"
                                                   : " last body byte bit flip"));
                body[index] ^= mask;
            }
        }
    }
    std::cout << "PASS A2: 1036 lengths, matching/corrupt CRCs and endpoint mutations\n";
}

// Match the brief's independent baseline generator, including timestamps,
// strings, every point field, and the absence of KernelExit.
std::vector<Event> benchmark_events() {
    constexpr int count = 20000;
    std::vector<Event> events;
    events.reserve(count);
    for (int i = 0; i < count; ++i) {
        Event event;
        event.seq = static_cast<std::uint64_t>(i + 1);
        event.wall_time_unix_ns = 1000000000LL * i;
        if (i % 3 == 0) {
            ResidualBatch batch;
            batch.window = static_cast<std::uint64_t>(i);
            batch.time = i * 0.1;
            for (std::uint32_t k = 0; k < 64; ++k)
                batch.points.push_back({"petsc_ksp", "T", k, 1.0 / (k + 1), 0, k, k});
            event.payload = std::move(batch);
        } else if (i % 3 == 1) {
            event.payload = Progress{static_cast<std::uint64_t>(i),
                                     i * 0.1,
                                     0.1,
                                     static_cast<double>(i) / count,
                                     "window done"};
        } else {
            event.payload = OutputAvailable{static_cast<std::uint64_t>(i),
                                            i * 0.1,
                                            "out/step-" + std::to_string(i) + ".vtkhdf",
                                            std::string(64, 'a')};
        }
        events.push_back(std::move(event));
    }
    return events;
}

template <class Fn>
double seconds(Fn&& fn) {
    const auto start = Clock::now();
    fn();
    return std::chrono::duration<double>(Clock::now() - start).count();
}

double median(std::array<double, 5> times) {
    std::sort(times.begin(), times.end());
    return times[2];
}

void efficiency() {
    TempDir directory;
    const auto events = benchmark_events();
    const auto path = directory.path / "benchmark.bin";
    write_events(path, events);
    const auto bytes = load(path); // Also warm the file cache, outside timing.
    const auto raw = records(bytes);
    std::size_t body_bytes = 0;
    for (const auto& record : raw)
        body_bytes += record.body.size();
    require(events.size() == 20000 && raw.size() == 20000, "T: benchmark event count");
    require(body_bytes == 19457145, "T: benchmark body bytes");
    require(bytes.size() == 19777145 && fs::file_size(path) == 19777145, "T: benchmark file bytes");
    require(!EventLogReader(path).last_kernel_exit(), "T: workload must have no KernelExit");

    volatile std::uint32_t checksum = 0;
    double oracle_s = std::numeric_limits<double>::max();
    for (unsigned repeat = 0; repeat < 3; ++repeat) {
        const auto elapsed = seconds([&] {
            for (const auto& record : raw)
                checksum = checksum + oracle(record.body);
        });
        oracle_s = std::min(oracle_s, elapsed);
    }
    require(oracle_s > 0, "T: oracle clock did not advance");
    std::array<double, 5> scans{}, recoveries{}, writes{};
    for (std::size_t i = 0; i < scans.size(); ++i) {
        std::optional<KernelExit> exit;
        scans[i] = seconds([&] { exit = EventLogReader(path).last_kernel_exit(); });
        require(!exit, "T1: scan returned an unexpected KernelExit");
    }
    for (std::size_t i = 0; i < recoveries.size(); ++i) {
        recoveries[i] = seconds([&] {
            EventLogWriter writer(path);
            writer.close();
        });
    }
    for (std::size_t i = 0; i < writes.size(); ++i) {
        const auto fresh = directory.path / ("write-" + std::to_string(i) + ".bin");
        require(!fs::exists(fresh), "T3: write path is not fresh");
        writes[i] = seconds([&] { write_events(fresh, events); });
        require(fs::file_size(fresh) == bytes.size(), "T3: incomplete output");
    }
    const auto scan_s = median(scans);
    const auto recover_s = median(recoveries);
    const auto write_s = median(writes);
    const auto scan_ratio = scan_s / oracle_s;
    const auto recover_ratio = recover_s / oracle_s;
    const auto write_ratio = write_s / oracle_s;
    const auto throughput = static_cast<double>(body_bytes) / oracle_s / 1e6;
    std::cout << std::setprecision(10) << "{\"events\":" << events.size()
              << ",\"body_bytes\":" << body_bytes << ",\"oracle_s\":" << oracle_s
              << ",\"oracle_MBps\":" << throughput << ",\"scan_s\":" << scan_s
              << ",\"recover_s\":" << recover_s << ",\"write_s\":" << write_s
              << ",\"scan_ratio\":" << scan_ratio << ",\"recover_ratio\":" << recover_ratio
              << ",\"write_ratio\":" << write_ratio << ",\"checksum\":" << checksum << "}\n"
              << std::flush;
    if (throughput < 100 || throughput > 2000)
        std::cerr << "warning: oracle throughput outside [100,2000] MB/s: " << throughput << '\n';
    bool passed = true;
    const auto gate = [&](const char* name, double ratio, double limit) {
        const bool ok = ratio <= limit;
        std::cout << (ok ? "PASS " : "FAIL ") << name << ": ratio " << ratio << " <= " << limit
                  << '\n';
        passed = passed && ok;
    };
    gate("T1 scan", scan_ratio, 0.50);
    gate("T2 recovery", recover_ratio, 0.50);
    gate("T3 write", write_ratio, 0.70);
    require(passed, "efficiency: CRC scan/recovery/write gates failed");
}

} // namespace

int main() {
    bool passed = true;
    const auto run = [&](const char* name, auto&& test) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
            passed = false;
        }
    };
    run("accuracy", [] {
        TempDir directory;
        writer_accuracy_and_recovery(directory.path);
        reader_accuracy(directory.path);
    });
    run("efficiency", efficiency);
    return passed ? 0 : 1;
}
