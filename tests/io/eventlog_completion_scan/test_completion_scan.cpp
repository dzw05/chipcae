#include "../../../schema/src/sha256.hpp"
#include "chipcae/io/event_log.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <concepts>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <spawn.h>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace evscan_probe {
struct Counts {
    bool enabled{};
    std::size_t attempts{}, deliveries{}, eof_probes{}, vector_capacity{};
    const chipcae::io::Event* traversal_event{};
    bool multiple_traversal_events{};
};
Counts& counts() {
    static thread_local Counts value;
    return value;
}
void allocation(std::size_t bytes) {
    auto& c = counts();
    // The probe fixture uses SSO strings and record bodies smaller than Event.
    // An Event-sized allocation identifies vector<Event> growth or reserve;
    // framing buffers and set nodes in this controlled fixture cannot match it.
    if (c.enabled && bytes >= sizeof(chipcae::io::Event) &&
        bytes % sizeof(chipcae::io::Event) == 0) {
        const auto capacity = bytes / sizeof(chipcae::io::Event);
        c.vector_capacity = std::max(c.vector_capacity, capacity);
    }
}
} // namespace evscan_probe

// Allocation observation is enabled only around the small single-pass probe.
void* operator new(std::size_t bytes) {
    if (void* ptr = std::malloc(bytes ? bytes : 1)) {
        evscan_probe::allocation(bytes);
        return ptr;
    }
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) {
    return ::operator new(bytes);
}
// Keep replacement deletes out of line: GCC otherwise diagnoses the inlined
// free against a call to operator new without seeing its matching malloc.
[[gnu::noinline]] void operator delete(void* ptr) noexcept {
    std::free(ptr);
}
[[gnu::noinline]] void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}
[[gnu::noinline]] void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
[[gnu::noinline]] void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

namespace chipcae::io {
namespace {
bool read_record(std::ifstream&, Event&, std::uint64_t&);
bool evscan_read_record(std::ifstream& in, Event& event, std::uint64_t& offset) {
    auto& c = evscan_probe::counts();
    if (!c.enabled)
        return read_record(in, event, offset);
    ++c.attempts;
    const bool delivered = read_record(in, event, offset);
    if (delivered) {
        ++c.deliveries;
        if (c.traversal_event && c.traversal_event != &event)
            c.multiple_traversal_events = true;
        c.traversal_event = &event;
    } else if (in.eof()) {
        ++c.eof_probes;
    }
    return delivered;
}
} // namespace
} // namespace chipcae::io

// Compile the actual production source in this test TU. Only read_record CALLS
// are intercepted; its definition and all framing/CRC/decoding code are intact.
// Static linking consequently needs no event_log.o from chipcae::io. This scoped
// seam keeps diagnostics out of production, and also exposes the private limit.
// Detect the declaration's first argument (std::ifstream&), versus call arguments.
#define EVSCAN_PROBE_std ~, 1,
#define EVSCAN_CHECK_IMPL(unused, value, ...) value
#define EVSCAN_CHECK(...) EVSCAN_CHECK_IMPL(__VA_ARGS__, 0, unused)
#define EVSCAN_DEFINITION(first) EVSCAN_CHECK(EVSCAN_PROBE_##first)
#define EVSCAN_RECORD_1(a, b, c) read_record(a, b, c)
#define EVSCAN_RECORD_0(a, b, c) evscan_read_record(a, b, c)
#define EVSCAN_SELECT_IMPL(n, a, b, c) EVSCAN_RECORD_##n(a, b, c)
#define EVSCAN_SELECT(n, a, b, c) EVSCAN_SELECT_IMPL(n, a, b, c)
#define read_record(a, b, c) EVSCAN_SELECT(EVSCAN_DEFINITION(a), a, b, c)
#include "../../../io/src/event_log.cpp"
#undef read_record
#undef EVSCAN_SELECT
#undef EVSCAN_SELECT_IMPL
#undef EVSCAN_RECORD_0
#undef EVSCAN_RECORD_1
#undef EVSCAN_DEFINITION
#undef EVSCAN_CHECK
#undef EVSCAN_CHECK_IMPL
#undef EVSCAN_PROBE_std

namespace {
using namespace chipcae::io;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Data = std::vector<std::uint8_t>;

void require(bool ok, const std::string& why) {
    if (!ok)
        throw std::runtime_error(why);
}
template <class Fn>
void throws(Fn&& fn, std::string_view message) {
    try {
        fn();
    } catch (const std::runtime_error& e) {
        require(std::string_view(e.what()).find(message) != std::string_view::npos,
                "wrong hard error: " + std::string(e.what()));
        return;
    }
    throw std::runtime_error("missing hard error: " + std::string(message));
}

struct TempDir {
    fs::path path;
    TempDir() {
        auto pattern = (fs::temp_directory_path() / "evscan-XXXXXX").string();
        require(::mkdtemp(pattern.data()) != nullptr, "mkdtemp failed");
        path = pattern;
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
Data load(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "cannot load fixture");
    Data data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    require(!in.bad(), "fixture read failed");
    return data;
}
void save(const fs::path& path, const Data& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()),
              static_cast<std::streamsize>(data.size()));
    out.close();
    require(bool(out), "fixture write failed");
}
std::string sha(const Data& data) {
    return chipcae::mesh::sha256(std::string(data.begin(), data.end()));
}
std::vector<std::string> entries(const fs::path& dir) {
    std::vector<std::string> result;
    for (const auto& item : fs::directory_iterator(dir))
        result.push_back(item.path().filename().string());
    std::sort(result.begin(), result.end());
    return result;
}
struct Snapshot {
    fs::path path;
    bool exists;
    Data bytes;
    std::vector<std::string> names;
    explicit Snapshot(fs::path p)
        : path(std::move(p)), exists(fs::exists(path)), bytes(exists ? load(path) : Data{}),
          names(entries(path.parent_path())) {}
    void unchanged() const {
        require(fs::exists(path) == exists, "scan created/deleted events.bin");
        require(entries(path.parent_path()) == names, "scan changed directory entries (salvage?)");
        if (exists) {
            const auto after = load(path);
            require(fs::file_size(path) == bytes.size(), "scan changed file size");
            require(after == bytes, "scan changed file bytes");
            require(sha(after) == sha(bytes), "scan changed SHA-256");
        }
    }
};
std::optional<KernelExit> reverse_exit(const std::vector<Event>& events) {
    for (auto it = events.rbegin(); it != events.rend(); ++it)
        if (const auto* exit = std::get_if<KernelExit>(&it->payload))
            return *exit;
    return std::nullopt;
}
template <class Reader>
constexpr bool has_last = requires(const Reader& r) {
    { r.last_kernel_exit() } -> std::same_as<std::optional<KernelExit>>;
};
template <class Reader>
constexpr bool has_for_each =
    requires(const Reader& r, const std::function<bool(const Event&)>& fn) {
        {
            r.for_each(std::uint64_t{}, static_cast<std::uint64_t*>(nullptr), fn)
        } -> std::same_as<void>;
    };
template <class Reader>
std::optional<KernelExit> last(const Reader& reader) {
    static_assert(has_last<Reader>, "completion scan must use the public API");
    return reader.last_kernel_exit();
}
template <class Reader>
void visit(const Reader& reader,
           std::uint64_t seq,
           std::uint64_t* cursor,
           const std::function<bool(const Event&)>& fn) {
    static_assert(has_for_each<Reader>, "callback traversal must use the public API");
    reader.for_each(seq, cursor, fn);
}
void same_exit(const std::optional<KernelExit>& got, const std::optional<KernelExit>& want) {
    require(got.has_value() == want.has_value(), "exit optional presence differs");
    if (want) {
        require(got->exit_code == want->exit_code, "exit_code differs");
        require(got->last_completed_window == want->last_completed_window, "exit window differs");
        require(got->reason == want->reason, "exit reason differs");
    }
}
void same_double(double got, double want) {
    require(std::bit_cast<std::uint64_t>(got) == std::bit_cast<std::uint64_t>(want),
            "floating-point bits differ");
}
void same_event(const Event& got, const Event& want) {
    require(got.seq == want.seq && got.wall_time_unix_ns == want.wall_time_unix_ns,
            "event metadata differs");
    require(got.payload.index() == want.payload.index(), "payload kind differs");
    std::visit(
        [&](const auto& x) {
            using T = std::decay_t<decltype(x)>;
            const auto& y = std::get<T>(want.payload);
            if constexpr (std::is_same_v<T, KernelHello> || std::is_same_v<T, KernelExit> ||
                          std::is_same_v<T, LogLine>) {
                if constexpr (std::is_same_v<T, LogLine>)
                    require(x.level == y.level && x.rank == y.rank && x.message == y.message &&
                                x.code == y.code && x.error_code == y.error_code,
                            "log fields differ");
                else
                    require(x == y, "hello/exit fields differ");
            } else if constexpr (std::is_same_v<T, Progress>) {
                require(x.window == y.window && x.message == y.message, "progress fields differ");
                same_double(x.time, y.time);
                same_double(x.dt, y.dt);
                same_double(x.fraction, y.fraction);
            } else if constexpr (std::is_same_v<T, Residual>) {
                require(x.solver == y.solver && x.field == y.field && x.window == y.window &&
                            x.iteration == y.iteration && x.flags == y.flags && x.code == y.code &&
                            x.error_code == y.error_code,
                        "residual fields differ");
                same_double(x.norm, y.norm);
            } else if constexpr (std::is_same_v<T, ResidualBatch>) {
                require(x.window == y.window && x.dropped_intermediate == y.dropped_intermediate &&
                            x.points.size() == y.points.size(),
                        "batch fields differ");
                same_double(x.time, y.time);
                for (std::size_t i = 0; i < x.points.size(); ++i) {
                    const auto& a = x.points[i];
                    const auto& b = y.points[i];
                    require(a.solver == b.solver && a.field == b.field &&
                                a.iteration == b.iteration && a.flags == b.flags &&
                                a.linear_iterations == b.linear_iterations &&
                                a.window_iterations == b.window_iterations,
                            "batch point fields differ");
                    same_double(a.norm, b.norm);
                }
            } else if constexpr (std::is_same_v<T, ControlAck>) {
                require(x.cmd_seq == y.cmd_seq && x.client_request_id == y.client_request_id &&
                            x.status == y.status && x.effective_step == y.effective_step &&
                            x.message == y.message,
                        "ack fields differ");
                same_double(x.effective_time, y.effective_time);
            } else if constexpr (std::is_same_v<T, State>) {
                require(x.value == y.value && x.window == y.window, "state fields differ");
                same_double(x.time, y.time);
            } else if constexpr (std::is_same_v<T, OutputAvailable>) {
                require(x.window == y.window && x.path == y.path && x.checksum == y.checksum,
                        "output fields differ");
                same_double(x.time, y.time);
            }
        },
        got.payload);
}
std::vector<std::uint64_t> write_events(const fs::path& path, const std::vector<Event>& events) {
    EventLogWriter writer(path);
    std::vector<std::uint64_t> ends;
    for (const auto& event : events) {
        writer.append(event);
        ends.push_back(fs::file_size(path));
    }
    writer.close();
    return ends;
}
std::vector<Event> mixed_events() {
    const double nan = std::bit_cast<double>(std::uint64_t{0x7ff8000000000042});
    KernelHello hello;
    hello.run_id = "synthetic";
    hello.attempt = 3;
    hello.protocols = {"run/v1", "control/v1"};
    hello.kernel_version = "test";
    hello.schema_bundle_hash = "schema";
    hello.plugins = {{"thermal", "2"}, {"elastic", "1"}};
    hello.ranks = 7;
    hello.vtkhdf_version = {2, 9};
    hello.case_sha256 = "case";
    hello.git_sha = "git";
    hello.protocol_version = "1";
    hello.features = {"resume", "crc"};
    return {
        {2, -999, hello},
        {5, 100, Progress{9, -0.0, 0.125, nan, std::string("a\0b", 3)}},
        {8, 101, Residual{"s", "f", 17, 23, nan, 31, "code", 37}},
        {11, 102, LogLine{-3, -7, "line", "ERR", 47}},
        {14, 103, State{State::Value::paused, 53, -0.0}},
        {17, 104, OutputAvailable{59, 0.125, "step.vtkhdf", "sha"}},
        {20,
         105,
         ResidualBatch{
             61, nan, {{"s", "f", 67, -0.0, 71, 73, 79}, {"x", "y", 83, 0.25, 89, 97, 101}}, 103}},
        {23, 106, ControlAck{107, "request", 109, 113, "accepted", -0.0}},
        {26, 107, KernelExit{-127, 119, std::string("first\0exit", 10)}},
        {29, 108, Progress{127, 0.25, 0.125, 1.0, "after"}},
        {32, 109, KernelExit{17, 131, "final exit"}},
        {35, 110, LogLine{3, 5, "after exit", "ok", 137}}};
}
void check_file(const fs::path& path,
                const std::vector<Event>& expected,
                std::optional<std::uint64_t> prefix_end = std::nullopt) {
    const Snapshot snapshot(path);
    const auto expected_cursor = prefix_end.value_or(snapshot.exists ? snapshot.bytes.size() : 0);
    std::uint64_t read_cursor = 0;
    const auto read = EventLogReader(path).read_from(0, &read_cursor);
    require(read.size() == expected.size(), "valid prefix length differs");
    require(read_cursor == expected_cursor, "read_from cursor must end at valid prefix");
    for (std::size_t i = 0; i < expected.size(); ++i)
        same_event(read[i], expected[i]);
    const auto got = last(EventLogReader(path));
    same_exit(got, reverse_exit(read));
    same_exit(got, reverse_exit(expected));
    std::vector<Event> visited;
    std::uint64_t cursor = 0;
    visit(EventLogReader(path), 0, &cursor, [&](const Event& e) {
        visited.push_back(e);
        return true;
    });
    require(visited.size() == expected.size(), "visit valid prefix length differs");
    for (std::size_t i = 0; i < expected.size(); ++i)
        same_event(visited[i], expected[i]);
    require(cursor == expected_cursor, "for_each cursor must end at valid prefix");
    snapshot.unchanged();
}
void functional_cases() {
    TempDir tmp;
    const auto events = mixed_events();
    check_file(tmp.path / "missing.bin", {});
    save(tmp.path / "empty.bin", {});
    check_file(tmp.path / "empty.bin", {});
    const std::vector<std::vector<Event>> cases = {
        {events[0]}, {events[8]}, {events[8], events[10]}, {events[8], events[9]}, events};
    for (std::size_t i = 0; i < cases.size(); ++i) {
        const auto path = tmp.path / ("case-" + std::to_string(i));
        write_events(path, cases[i]);
        check_file(path, cases[i]);
    }
    std::uint64_t cursor = 999;
    std::size_t callbacks = 0;
    visit(EventLogReader(tmp.path / "missing.bin"), 0, &cursor, [&](const Event&) {
        ++callbacks;
        return true;
    });
    require(cursor == 0 && callbacks == 0, "missing file cursor/callback behavior differs");
}
std::uint32_t little32(const Data& b, std::size_t offset) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= std::uint32_t{b.at(offset + i)} << (8 * i);
    return value;
}
void set32(Data& b, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        b.at(offset + i) = static_cast<std::uint8_t>(value >> (8 * i));
}
std::uint32_t fixture_crc(const Data& b) {
    std::uint32_t value = 0xffffffffu;
    for (auto byte : b) {
        value ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit)
            value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0);
    }
    return value ^ 0xffffffffu;
}
void tail_cases() {
    TempDir tmp;
    const auto events = mixed_events();
    const auto original = tmp.path / "original";
    const auto ends = write_events(original, events);
    const auto bytes = load(original);
    const auto start = static_cast<std::size_t>(ends[9]); // final exit begins here
    const std::vector<Event> prefix(events.begin(), events.begin() + 10);
    for (const auto length : {std::size_t{3}, std::size_t{11}, std::size_t{19}}) {
        const auto path = tmp.path / ("partial-" + std::to_string(length));
        save(path,
             Data(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(start + length)));
        check_file(path, prefix, ends[9]);
    }
    auto bad = bytes;
    bad[start + 12] ^= 0x80; // corrupt CRC before a later, valid LogLine
    save(tmp.path / "crc-before-later", bad);
    check_file(tmp.path / "crc-before-later", prefix, ends[9]);
    bad.resize(static_cast<std::size_t>(ends[10]));
    save(tmp.path / "crc-final-exit", bad);
    check_file(tmp.path / "crc-final-exit", prefix, ends[9]);
    bad = bytes;
    bad[static_cast<std::size_t>(ends[7]) + 16] ^= 1; // first exit CRC mismatch; later exit exists
    save(tmp.path / "crc-before-exits", bad);
    check_file(tmp.path / "crc-before-exits",
               std::vector<Event>(events.begin(), events.begin() + 8),
               ends[7]);
    // No 64 MiB fixture: the production constant must remain unchanged and an
    // oversized header is enough to test the bound before body allocation.
    require(chipcae::io::kMaxRecordBytes == 64u * 1024u * 1024u, "record limit changed");
    bad.assign(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(start + 16));
    set32(bad, start + 8, 64u * 1024u * 1024u + 1u);
    save(tmp.path / "oversized", bad);
    check_file(tmp.path / "oversized", prefix, ends[9]);
    for (auto kind : {0, 1, 2}) {
        bad = bytes;
        if (kind == 0) {
            bad[start] = 'X';
        } else {
            if (kind == 1)
                bad[start + 16 + 16] = 255;
            else
                set32(bad, start + 16 + 29, 0xffffffffu); // invalid reason length, valid CRC
            const auto size = little32(bad, start + 8);
            const Data body(bad.begin() + static_cast<std::ptrdiff_t>(start + 16),
                            bad.begin() + static_cast<std::ptrdiff_t>(start + 16 + size));
            set32(bad, start + 12, fixture_crc(body));
        }
        const auto path = tmp.path / ("hard-" + std::to_string(kind));
        save(path, bad);
        const Snapshot snapshot(path);
        const auto error = kind == 0   ? "invalid event log magic"
                           : kind == 1 ? "unknown event payload kind"
                                       : "truncated event string";
        throws([&] { (void)last(EventLogReader(path)); }, error);
        throws([&] { (void)EventLogReader(path).read_from(0); }, error);
        throws([&] { visit(EventLogReader(path), 0, nullptr, [](const Event&) { return true; }); },
               error);
        snapshot.unchanged();
    }
}
// Catch eager publication of read_from's output cursor: baseline publishes it
// only after normal termination, even when some records decoded successfully.
void hard_error_cursor(bool nonzero_boundary) {
    TempDir tmp;
    const auto path = tmp.path / "events.bin";
    const auto events = mixed_events();
    const auto ends = write_events(path, events);
    auto bytes = load(path);
    bytes[static_cast<std::size_t>(ends[9])] = 'X';
    save(path, bytes);
    const Snapshot snapshot(path);
    const std::uint64_t initial = nonzero_boundary ? ends[2] : 0;
    const std::size_t first = nonzero_boundary ? 3 : 0;

    // Direct callbacks keep the progressive cursor, including on a hard error.
    std::uint64_t visit_cursor = initial;
    std::size_t callbacks = 0;
    throws(
        [&] {
            visit(EventLogReader(path), 0, &visit_cursor, [&](const Event& e) {
                require(first + callbacks < 10, "callback delivered past valid prefix");
                same_event(e, events[first + callbacks++]);
                return true;
            });
        },
        "invalid event log magic");
    require(callbacks == 10 - first && visit_cursor == ends[9],
            "for_each must retain progress through the valid prefix on hard error");

    // A fresh reader must validate the nonzero boundary before encountering the
    // hard tail; that validation must not publish a new caller cursor either.
    std::uint64_t read_cursor = initial;
    throws([&] { (void)EventLogReader(path).read_from(0, &read_cursor); },
           "invalid event log magic");
    snapshot.unchanged();
    require(read_cursor == initial,
            "read_from changed caller cursor on hard error: initial=" + std::to_string(initial) +
                ", actual=" + std::to_string(read_cursor));
}
void physical_order() {
    TempDir tmp;
    const auto source = tmp.path / "source";
    const auto path = tmp.path / "reordered.bin";
    const auto events = mixed_events();
    const auto ends = write_events(source, events);
    const auto bytes = load(source);
    Data reordered;
    std::vector<Event> expected;
    // Readers preserve physical order even for duplicate/decreasing sequences.
    // The last physical exit here has a smaller sequence than the first one.
    for (const std::size_t i : {10u, 0u, 8u, 8u, 9u}) {
        const auto first = i == 0 ? 0 : ends[i - 1];
        reordered.insert(reordered.end(),
                         bytes.begin() + static_cast<std::ptrdiff_t>(first),
                         bytes.begin() + static_cast<std::ptrdiff_t>(ends[i]));
        expected.push_back(events[i]);
    }
    save(path, reordered);
    check_file(path, expected);
    std::vector<Event> filtered;
    visit(EventLogReader(path), 26, nullptr, [&](const Event& e) {
        filtered.push_back(e);
        return true;
    });
    require(filtered.size() == 4, "physical-order inclusive filter count differs");
    for (std::size_t i = 0; i < filtered.size(); ++i)
        same_event(filtered[i], expected[i == 0 ? 0 : i + 1]);
}
void cursor_cases() {
    TempDir tmp;
    const auto path = tmp.path / "events.bin";
    const auto events = mixed_events();
    const auto ends = write_events(path, events);
    const Snapshot snapshot(path);
    EventLogReader reader(path);
    std::uint64_t cursor = 0;
    std::vector<Event> delivered;
    visit(reader, 20, &cursor, [&](const Event& e) {
        delivered.push_back(e);
        return true;
    });
    require(delivered.size() == 6 && delivered.front().seq == 20, "filter must be inclusive");
    const auto reference = EventLogReader(path).read_from(20);
    for (std::size_t i = 0; i < delivered.size(); ++i)
        same_event(delivered[i], reference[i]);
    require(cursor == ends.back(), "filtered records must advance cursor");
    delivered.clear();
    visit(reader, 0, &cursor, [&](const Event& e) {
        delivered.push_back(e);
        return true;
    });
    require(delivered.empty(), "EOF polling duplicated events");
    for (auto requested : {ends[3], std::uint64_t{1}, ends.back() + 100}) {
        cursor = requested;
        delivered.clear();
        visit(EventLogReader(path), 0, &cursor, [&](const Event& e) {
            delivered.push_back(e);
            return true;
        });
        const std::size_t first = requested == ends[3] ? 4 : 0;
        require(delivered.size() == events.size() - first, "fresh/invalid cursor count differs");
        for (std::size_t i = 0; i < delivered.size(); ++i)
            same_event(delivered[i], events[i + first]);
        require(cursor == ends.back(), "fresh/invalid cursor output differs");
    }
    cursor = 0;
    std::size_t visits = 0;
    visit(reader, 1000, &cursor, [&](const Event&) {
        ++visits;
        return true;
    });
    require(visits == 0 && cursor == ends.back(), "all-filtered scan must reach EOF");
    snapshot.unchanged();
    EventLogWriter writer(path);
    const Event appended{38, 111, KernelExit{-5, 149, "appended"}};
    writer.append(appended);
    writer.close();
    delivered.clear();
    visit(reader, 0, &cursor, [&](const Event& e) {
        delivered.push_back(e);
        return true;
    });
    require(delivered.size() == 1, "append resume must deliver exactly one new event");
    same_event(delivered.front(), appended);
    fs::resize_file(path, ends[1]);
    delivered.clear();
    visit(reader, 0, &cursor, [&](const Event& e) {
        delivered.push_back(e);
        return true;
    });
    require(delivered.size() == 2 && cursor == ends[1], "shrink must invalidate cached offsets");
    same_event(delivered[0], events[0]);
    same_event(delivered[1], events[1]);
}
void stop_cases() {
    TempDir tmp;
    const auto path = tmp.path / "events.bin";
    const auto events = mixed_events();
    const auto ends = write_events(path, events);
    const Snapshot snapshot(path);
    for (std::size_t k : {std::size_t{1}, std::size_t{5}, events.size()}) {
        EventLogReader reader(path);
        std::uint64_t cursor = 0;
        std::size_t callbacks = 0;
        visit(reader, 0, &cursor, [&](const Event& e) {
            same_event(e, events[callbacks]);
            return ++callbacks < k;
        });
        require(callbacks == k, "stop invoked extra callbacks");
        require(cursor == ends[k - 1], "stop cursor must be end of last delivered record");
        visit(reader, 0, &cursor, [&](const Event& e) {
            same_event(e, events[callbacks++]);
            return true;
        });
        require(callbacks == events.size(), "resume did not start at k+1");
    }
    snapshot.unchanged();
}
void stop_before_hard_tail() {
    TempDir tmp;
    const auto path = tmp.path / "events.bin";
    const auto events = mixed_events();
    const auto ends = write_events(path, events);
    auto bytes = load(path);
    bytes[static_cast<std::size_t>(ends[0])] = 'X';
    save(path, bytes);
    const Snapshot snapshot(path);
    std::uint64_t cursor = 0;
    std::size_t callbacks = 0;
    visit(EventLogReader(path), 0, &cursor, [&](const Event& e) {
        ++callbacks;
        same_event(e, events[0]);
        return false;
    });
    require(callbacks == 1 && cursor == ends[0], "stop decoded the next invalid record");
    snapshot.unchanged();
}
void generate(const fs::path& path, std::size_t n) {
    EventLogWriter writer(path);
    for (std::size_t i = 0; i < n; ++i)
        writer.append(Event{static_cast<std::uint64_t>(i + 1),
                            static_cast<std::int64_t>(i + 100),
                            Progress{17, 0.25, 0.125, 0.5, "step"}});
    writer.append(Event{static_cast<std::uint64_t>(n + 1), 999, KernelExit{-7, 211, "fixed exit"}});
    writer.close();
}
struct ProbeScope {
    ProbeScope() {
        evscan_probe::counts() = {};
        evscan_probe::counts().enabled = true;
    }
    ~ProbeScope() { evscan_probe::counts().enabled = false; }
};
void single_pass() {
    TempDir tmp;
    const auto path = tmp.path / "events.bin";
    constexpr std::size_t n = 97;
    generate(path, n);
    EventLogReader reader(path);
    {
        ProbeScope scope;
        const auto exit = last(reader);
        require(exit && exit->exit_code == -7 && exit->last_completed_window == 211 &&
                    exit->reason == "fixed exit",
                "probe result differs");
    }
    const auto c = evscan_probe::counts();
    std::cout << "probe deliveries=" << c.deliveries << " attempts=" << c.attempts
              << " eof=" << c.eof_probes << " traversal_events=" << (c.traversal_event ? 1 : 0)
              << " vector_capacity=" << c.vector_capacity << '\n';
    require(c.deliveries == n + 1, "last must successfully decode each record exactly once");
    require(c.attempts == n + 2 && c.eof_probes == 1, "count final EOF attempt separately");
    require(c.traversal_event && !c.multiple_traversal_events, "must reuse one traversal Event");
    require(c.vector_capacity == 0, "last accumulated an event vector");
}
void stop_decode_probe() {
    TempDir tmp;
    const auto path = tmp.path / "events.bin";
    generate(path, 97);
    EventLogReader reader(path);
    std::uint64_t cursor = 0;
    std::size_t callbacks = 0;
    {
        ProbeScope scope;
        visit(reader, 0, &cursor, [&](const Event&) { return ++callbacks < 5; });
    }
    const auto c = evscan_probe::counts();
    require(callbacks == 5, "callback counter differs");
    require(c.deliveries == 5 && c.attempts == 5 && c.eof_probes == 0,
            "false callback must stop before another read_record attempt");
}
long rss_kib() {
    rusage usage{};
    require(::getrusage(RUSAGE_SELF, &usage) == 0, "getrusage failed");
#if defined(__APPLE__)
    return usage.ru_maxrss / 1024;
#else
    return usage.ru_maxrss;
#endif
}
int rss_child(const std::string& mode, std::size_t n, const fs::path& dir) {
    EventLogReader reader(dir / (std::to_string(n) + ".bin"));
    const auto before = rss_kib();
    std::optional<KernelExit> result;
    // Keep the reference vector alive through the second measurement.
    std::vector<Event> events;
    if (mode == "last")
        result = last(reader);
    else if (mode == "ref") {
        events = reader.read_from(0);
        result = reverse_exit(events);
    } else
        throw std::runtime_error("invalid child mode");
    const auto after = rss_kib();
    require(result && result->exit_code == -7 && result->last_completed_window == 211 &&
                result->reason == "fixed exit",
            "RSS child result differs");
    require(after >= before, "RSS high-water mark decreased");
    if (mode == "ref")
        require(events.size() == n + 1, "reference child event count differs");
    std::cout << after - before << '\n';
    return 0;
}
class Fd {
public:
    explicit Fd(int fd) : fd_(fd) {}
    ~Fd() {
        if (fd_ >= 0)
            ::close(fd_);
    }
    int get() const { return fd_; }
    void close() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;

private:
    int fd_;
};
class SpawnActions {
public:
    SpawnActions() {
        require(posix_spawn_file_actions_init(&value) == 0, "spawn actions init failed");
    }
    ~SpawnActions() { posix_spawn_file_actions_destroy(&value); }
    posix_spawn_file_actions_t value{};
};
long child_measure(const fs::path& executable,
                   const fs::path& dir,
                   const std::string& mode,
                   std::size_t n) {
    int fds[2];
    require(::pipe(fds) == 0, "pipe failed");
    Fd input(fds[0]), output(fds[1]);
    SpawnActions actions;
    require(posix_spawn_file_actions_adddup2(&actions.value, output.get(), STDOUT_FILENO) == 0 &&
                posix_spawn_file_actions_addclose(&actions.value, input.get()) == 0 &&
                posix_spawn_file_actions_addclose(&actions.value, output.get()) == 0,
            "spawn actions setup failed");
    std::array<std::string, 5> args{
        executable.string(), "rss_child", mode, std::to_string(n), dir.string()};
    std::array<char*, 6> argv{};
    for (std::size_t i = 0; i < args.size(); ++i)
        argv[i] = args[i].data();
    pid_t pid{};
    const int error = posix_spawn(&pid, argv[0], &actions.value, nullptr, argv.data(), environ);
    require(error == 0, "posix_spawn failed: " + std::to_string(error));
    output.close();
    std::string message;
    std::array<char, 128> chunk{};
    bool read_ok = true;
    for (;;) {
        const auto count = ::read(input.get(), chunk.data(), chunk.size());
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0) {
            read_ok = false;
            break;
        }
        if (count == 0)
            break;
        message.append(chunk.data(), static_cast<std::size_t>(count));
    }
    int status{};
    pid_t waited;
    do {
        waited = ::waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    require(waited == pid, "waitpid failed");
    require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "RSS child failed: " + message);
    require(read_ok, "RSS pipe read failed");
    std::istringstream parse(message);
    long value = -1;
    require(bool(parse >> value) && value >= 0, "invalid child measurement: " + message);
    parse >> std::ws;
    require(parse.eof(), "extra child output: " + message);
    return value;
}
fs::path self_path(const char* argv0) {
    fs::path path(argv0);
    if (path.has_parent_path())
        return fs::canonical(fs::absolute(path));
    const char* env = std::getenv("PATH");
    require(env != nullptr, "PATH missing while resolving executable");
    std::istringstream parts(env);
    std::string part;
    while (std::getline(parts, part, ':')) {
        const auto candidate = (part.empty() ? fs::current_path() : fs::path(part)) / path;
        if (::access(candidate.c_str(), X_OK) == 0)
            return fs::canonical(fs::absolute(candidate));
    }
    throw std::runtime_error("cannot resolve absolute executable path");
}
void warm(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "cannot warm fixture");
    std::array<char, 64 * 1024> buffer{};
    while (in.read(buffer.data(), buffer.size())) {
    }
    require(in.eof() && !in.bad(), "warm fixture read failed");
}
template <class T>
T median(std::array<T, 3> values) {
    std::sort(values.begin(), values.end());
    return values[1];
}
template <class T>
void json_array(const std::array<T, 3>& values) {
    std::cout << '[' << values[0] << ',' << values[1] << ',' << values[2] << ']';
}
void performance(const fs::path& executable) {
    TempDir tmp;
    constexpr std::size_t small = 50000, large = 200000;
    generate(tmp.path / "50000.bin", small);
    generate(tmp.path / "200000.bin", large);
    std::array<long, 3> last_small{}, last_large{}, ref_small{}, ref_large{};
    for (std::size_t i = 0; i < 3; ++i) {
        last_small[i] = child_measure(executable, tmp.path, "last", small);
        ref_small[i] = child_measure(executable, tmp.path, "ref", small);
        last_large[i] = child_measure(executable, tmp.path, "last", large);
        ref_large[i] = child_measure(executable, tmp.path, "ref", large);
    }
    const auto minimum = [](const auto& values) {
        return *std::min_element(values.begin(), values.end());
    };
    const auto last_delta = minimum(last_large) - minimum(last_small);
    const auto ref_delta = minimum(ref_large) - minimum(ref_small);
    const auto path = tmp.path / "200000.bin";
    warm(path);
    std::array<double, 3> last_times{}, ref_times{};
    for (std::size_t i = 0; i < 3; ++i) {
        // Fresh readers and identical boundaries: include result destruction
        // (and reader boundary-cache destruction) in both measurements.
        auto start = Clock::now();
        {
            EventLogReader reader(path);
            const auto events = reader.read_from(0);
            same_exit(reverse_exit(events), KernelExit{-7, 211, "fixed exit"});
        }
        ref_times[i] = std::chrono::duration<double>(Clock::now() - start).count();
        start = Clock::now();
        {
            EventLogReader reader(path);
            same_exit(last(reader), KernelExit{-7, 211, "fixed exit"});
        }
        last_times[i] = std::chrono::duration<double>(Clock::now() - start).count();
    }
    const bool m1 = last_delta <= 4096;
    const bool m2 = ref_delta >= 32768;
    const bool t1 = median(last_times) <= 1.25 * median(ref_times);
    std::cout << std::setprecision(9) << std::boolalpha
              << "{\"last_api\":" << has_last<EventLogReader> << ",\"last50k_kib\":";
    json_array(last_small);
    std::cout << ",\"last200k_kib\":";
    json_array(last_large);
    std::cout << ",\"ref50k_kib\":";
    json_array(ref_small);
    std::cout << ",\"ref200k_kib\":";
    json_array(ref_large);
    std::cout << ",\"min_last50k_kib\":" << minimum(last_small)
              << ",\"min_last200k_kib\":" << minimum(last_large)
              << ",\"min_ref50k_kib\":" << minimum(ref_small)
              << ",\"min_ref200k_kib\":" << minimum(ref_large)
              << ",\"last_delta_kib\":" << last_delta << ",\"ref_delta_kib\":" << ref_delta
              << ",\"last_seconds\":";
    json_array(last_times);
    std::cout << ",\"ref_seconds\":";
    json_array(ref_times);
    std::cout << ",\"median_last_seconds\":" << median(last_times)
              << ",\"median_ref_seconds\":" << median(ref_times) << ",\"M1\":" << m1
              << ",\"M2\":" << m2 << ",\"T1\":" << t1 << "}\n";
    require(m1,
            "M1: min(last200k)-min(last50k)=" + std::to_string(last_delta) +
                " KiB exceeds 4096 KiB; missing bounded-memory completion scan");
    require(m2, "M2: reference memory slope below 32768 KiB; measurement ineffective");
    require(t1, "T1: median(last) exceeds 1.25 * median(ref)");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 5 && std::string_view(argv[1]) == "rss_child") {
            std::size_t consumed = 0;
            const auto n = std::stoull(argv[3], &consumed);
            require(consumed == std::string_view(argv[3]).size() && (n == 50000 || n == 200000),
                    "invalid child fixture size");
            return rss_child(argv[2], static_cast<std::size_t>(n), argv[4]);
        }
        require(argc == 1, "invalid arguments");
        int failures = 0;
        const auto run = [&](const char* name, const auto& fn) {
            try {
                fn();
                std::cout << "PASS " << name << '\n';
            } catch (const std::exception& e) {
                ++failures;
                std::cerr << "FAIL " << name << ": " << e.what() << '\n';
            }
        };
        run("functional equivalence and immutable files", functional_cases);
        run("valid prefixes, record limit and hard errors", tail_cases);
        run("read_from preserves zero cursor on hard error", [&] { hard_error_cursor(false); });
        run("read_from preserves nonzero cursor on hard error", [&] { hard_error_cursor(true); });
        run("physical record order and duplicate sequences", physical_order);
        run("inclusive filtering, polling, append and shrink", cursor_cases);
        run("early-stop cursor and resumption", stop_cases);
        run("early stop does not decode hard tail", stop_before_hard_tail);
        run("single-pass decode and event storage", single_pass);
        run("early-stop independent decode probe", stop_decode_probe);
        if constexpr (EVSCAN_RELEASE_ACCEPTANCE) {
            run("Release memory and time gates", [&] { performance(self_path(argv[0])); });
        } else {
            std::cout << "INFO memory and time gates require the Release configuration\n";
        }
        run("required public APIs", [&] {
            require(has_last<EventLogReader> && has_for_each<EventLogReader>,
                    "missing EventLogReader::last_kernel_exit / for_each APIs");
        });
        std::cout << "acceptance failures=" << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL harness: " << e.what() << '\n';
        return 1;
    }
}
