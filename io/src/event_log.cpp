#include "chipcae/io/event_log.hpp"

#include <array>
#include <bit>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>

namespace chipcae::io {
namespace {
constexpr std::array<char, 8> magic{'C', 'A', 'E', 'L', 'O', 'G', '1', '\0'};
constexpr std::uint32_t kMaxRecordBytes = 64u * 1024u * 1024u;
using Bytes = std::vector<std::uint8_t>;
template <class T>
void put(Bytes& b, T value) {
    static_assert(std::is_integral_v<T> || std::is_floating_point_v<T>);
    std::uint64_t bits{};
    if constexpr (std::is_floating_point_v<T>) {
        if constexpr (sizeof(T) == 8)
            bits = std::bit_cast<std::uint64_t>(value);
        else
            bits = std::bit_cast<std::uint32_t>(value);
    } else
        bits = static_cast<std::make_unsigned_t<T>>(value);
    for (std::size_t i = 0; i < sizeof(T); ++i)
        b.push_back(static_cast<std::uint8_t>(bits >> (i * 8)));
}
template <class T>
T get(const Bytes& b, std::size_t& p) {
    if (b.size() - p < sizeof(T))
        throw std::runtime_error("truncated event record");
    std::uint64_t bits{};
    for (std::size_t i = 0; i < sizeof(T); ++i)
        bits |= static_cast<std::uint64_t>(b[p++]) << (i * 8);
    if constexpr (std::is_floating_point_v<T>) {
        if constexpr (sizeof(T) == 8)
            return std::bit_cast<T>(bits);
        else
            return std::bit_cast<T>(static_cast<std::uint32_t>(bits));
    } else
        return static_cast<T>(static_cast<std::make_unsigned_t<T>>(bits));
}
void put_string(Bytes& b, const std::string& s) {
    if (s.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("event string too long");
    put(b, static_cast<std::uint32_t>(s.size()));
    b.insert(b.end(), s.begin(), s.end());
}
std::string get_string(const Bytes& b, std::size_t& p) {
    const auto n = get<std::uint32_t>(b, p);
    if (b.size() - p < n)
        throw std::runtime_error("truncated event string");
    std::string s(reinterpret_cast<const char*>(b.data() + p), n);
    p += n;
    return s;
}
template <class T, class Write>
void put_list(Bytes& b, const std::vector<T>& values, Write write) {
    if (values.size() > kMaxRecordBytes / 4)
        throw std::length_error("event list too long");
    put(b, static_cast<std::uint32_t>(values.size()));
    for (const auto& value : values)
        write(b, value);
}
template <class T, class Read>
std::vector<T> get_list(const Bytes& b, std::size_t& p, Read read) {
    const auto count = get<std::uint32_t>(b, p);
    if (count > (b.size() - p) / 4)
        throw std::runtime_error("truncated event list");
    std::vector<T> values;
    for (std::uint32_t i = 0; i < count; ++i)
        values.push_back(read(b, p));
    return values;
}
void put_plugin(Bytes& b, const Plugin& plugin) {
    put_string(b, plugin.key);
    put_string(b, plugin.version);
}
Plugin get_plugin(const Bytes& b, std::size_t& p) {
    Plugin plugin;
    plugin.key = get_string(b, p);
    plugin.version = get_string(b, p);
    return plugin;
}
constexpr auto make_crc32_tables() {
    std::array<std::array<std::uint32_t, 256>, 8> tables{};
    for (std::size_t i = 0; i < tables[0].size(); ++i) {
        auto crc = static_cast<std::uint32_t>(i);
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
        tables[0][i] = crc;
    }
    for (std::size_t table = 1; table < tables.size(); ++table) {
        for (std::size_t i = 0; i < tables[table].size(); ++i) {
            const auto crc = tables[table - 1][i];
            tables[table][i] = (crc >> 8) ^ tables[0][crc & 255u];
        }
    }
    return tables;
}
constexpr auto crc32_tables = make_crc32_tables();

std::uint32_t crc32(const Bytes& b) {
    std::uint32_t crc = 0xFFFFFFFFu;
    std::size_t i = 0;
    for (; b.size() - i >= 8; i += 8) {
        // Assemble little-endian bytes explicitly, independent of alignment and host endianness.
        const auto word = crc ^ static_cast<std::uint32_t>(b[i]) ^
                          (static_cast<std::uint32_t>(b[i + 1]) << 8) ^
                          (static_cast<std::uint32_t>(b[i + 2]) << 16) ^
                          (static_cast<std::uint32_t>(b[i + 3]) << 24);
        crc = crc32_tables[7][word & 255u] ^ crc32_tables[6][(word >> 8) & 255u] ^
              crc32_tables[5][(word >> 16) & 255u] ^ crc32_tables[4][word >> 24] ^
              crc32_tables[3][b[i + 4]] ^ crc32_tables[2][b[i + 5]] ^ crc32_tables[1][b[i + 6]] ^
              crc32_tables[0][b[i + 7]];
    }
    for (; i < b.size(); ++i)
        crc = (crc >> 8) ^ crc32_tables[0][(crc ^ b[i]) & 255u];
    return crc ^ 0xFFFFFFFFu;
}
void encode(const Event& e, Bytes& b) {
    b.clear();
    put(b, e.seq);
    put(b, e.wall_time_unix_ns);
    std::visit(
        [&](const auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, KernelHello>) {
                put(b, std::uint8_t{15});
                put_string(b, x.run_id);
                put(b, x.attempt);
                put_list(b, x.protocols, put_string);
                put_string(b, x.kernel_version);
                put_string(b, x.schema_bundle_hash);
                put_list(b, x.plugins, put_plugin);
                put(b, x.ranks);
                put(b, x.event_log_format);
                put_list(b, x.vtkhdf_version, put<std::uint32_t>);
                put_string(b, x.case_sha256);
                put_string(b, x.git_sha);
                put_string(b, x.protocol_version);
                put_list(b, x.features, put_string);
            } else if constexpr (std::is_same_v<T, Progress>) {
                put(b, std::uint8_t{10});
                put(b, x.window);
                put(b, x.time);
                put(b, x.dt);
                put(b, x.fraction);
                put_string(b, x.message);
            } else if constexpr (std::is_same_v<T, Residual>) {
                put(b, std::uint8_t{11});
                put_string(b, x.solver);
                put_string(b, x.field);
                put(b, x.window);
                put(b, x.iteration);
                put(b, x.norm);
                put(b, x.flags);
                put_string(b, x.code);
                put(b, x.error_code);
            } else if constexpr (std::is_same_v<T, LogLine>) {
                put(b, std::uint8_t{20});
                put(b, x.level);
                put(b, x.rank);
                put_string(b, x.message);
                put_string(b, x.code);
                put(b, x.error_code);
            } else if constexpr (std::is_same_v<T, State>) {
                put(b, std::uint8_t{21});
                put(b, static_cast<std::uint8_t>(x.value));
                put(b, x.window);
                put(b, x.time);
            } else if constexpr (std::is_same_v<T, OutputAvailable>) {
                put(b, std::uint8_t{22});
                put(b, x.window);
                put(b, x.time);
                put_string(b, x.path);
                put_string(b, x.checksum);
            } else if constexpr (std::is_same_v<T, ControlAck>) {
                put(b, std::uint8_t{17});
                put(b, x.cmd_seq);
                put_string(b, x.client_request_id);
                put(b, x.status);
                put(b, x.effective_step);
                put_string(b, x.message);
                put(b, x.effective_time);
            } else if constexpr (std::is_same_v<T, ResidualBatch>) {
                put(b, std::uint8_t{18});
                put(b, x.window);
                put(b, x.time);
                if (x.points.size() > kMaxRecordBytes / 32)
                    throw std::length_error("residual batch too large");
                put(b, static_cast<std::uint32_t>(x.points.size()));
                for (const auto& point : x.points) {
                    put_string(b, point.solver);
                    put_string(b, point.field);
                    put(b, point.iteration);
                    put(b, point.norm);
                    put(b, point.flags);
                    put(b, point.linear_iterations);
                    put(b, point.window_iterations);
                }
                put(b, x.dropped_intermediate);
            } else if constexpr (std::is_same_v<T, KernelExit>) {
                put(b, std::uint8_t{19});
                put(b, x.exit_code);
                put(b, x.last_completed_window);
                put_string(b, x.reason);
            }
        },
        e.payload);
}
Event decode(const Bytes& b) {
    std::size_t p = 0;
    Event e;
    e.seq = get<std::uint64_t>(b, p);
    e.wall_time_unix_ns = get<std::int64_t>(b, p);
    switch (get<std::uint8_t>(b, p)) {
    case 15: {
        KernelHello x;
        x.run_id = get_string(b, p);
        x.attempt = get<std::uint32_t>(b, p);
        x.protocols = get_list<std::string>(b, p, get_string);
        x.kernel_version = get_string(b, p);
        x.schema_bundle_hash = get_string(b, p);
        x.plugins = get_list<Plugin>(b, p, get_plugin);
        x.ranks = get<std::uint32_t>(b, p);
        x.event_log_format = get<std::uint32_t>(b, p);
        x.vtkhdf_version = get_list<std::uint32_t>(b, p, get<std::uint32_t>);
        x.case_sha256 = get_string(b, p);
        x.git_sha = get_string(b, p);
        x.protocol_version = get_string(b, p);
        x.features = get_list<std::string>(b, p, get_string);
        e.payload = std::move(x);
        break;
    }
    case 10: {
        Progress x;
        x.window = get<std::uint64_t>(b, p);
        x.time = get<double>(b, p);
        x.dt = get<double>(b, p);
        x.fraction = get<double>(b, p);
        x.message = get_string(b, p);
        e.payload = std::move(x);
        break;
    }
    case 11: {
        Residual x;
        x.solver = get_string(b, p);
        x.field = get_string(b, p);
        x.window = get<std::uint64_t>(b, p);
        x.iteration = get<std::uint32_t>(b, p);
        x.norm = get<double>(b, p);
        x.flags = get<std::uint32_t>(b, p);
        x.code = get_string(b, p);
        x.error_code = get<std::uint32_t>(b, p);
        e.payload = std::move(x);
        break;
    }
    case 20: {
        LogLine x;
        x.level = get<std::int32_t>(b, p);
        x.rank = get<std::int32_t>(b, p);
        x.message = get_string(b, p);
        x.code = get_string(b, p);
        x.error_code = get<std::uint32_t>(b, p);
        e.payload = std::move(x);
        break;
    }
    case 21: {
        State x;
        const auto v = get<std::uint8_t>(b, p);
        if (v > 5)
            throw std::runtime_error("invalid state value");
        x.value = static_cast<State::Value>(v);
        x.window = get<std::uint64_t>(b, p);
        x.time = get<double>(b, p);
        e.payload = x;
        break;
    }
    case 22: {
        OutputAvailable x;
        x.window = get<std::uint64_t>(b, p);
        x.time = get<double>(b, p);
        x.path = get_string(b, p);
        x.checksum = get_string(b, p);
        e.payload = std::move(x);
        break;
    }
    case 17: {
        ControlAck x;
        x.cmd_seq = get<std::uint64_t>(b, p);
        x.client_request_id = get_string(b, p);
        x.status = get<std::uint32_t>(b, p);
        x.effective_step = get<std::uint64_t>(b, p);
        x.message = get_string(b, p);
        x.effective_time = get<double>(b, p);
        e.payload = std::move(x);
        break;
    }
    case 18: {
        ResidualBatch x;
        x.window = get<std::uint64_t>(b, p);
        x.time = get<double>(b, p);
        const auto count = get<std::uint32_t>(b, p);
        if (count > (b.size() - p) / 28)
            throw std::runtime_error("truncated residual batch");
        x.points.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            ResidualBatchPoint point;
            point.solver = get_string(b, p);
            point.field = get_string(b, p);
            point.iteration = get<std::uint32_t>(b, p);
            point.norm = get<double>(b, p);
            point.flags = get<std::uint32_t>(b, p);
            point.linear_iterations = get<std::uint32_t>(b, p);
            point.window_iterations = get<std::uint32_t>(b, p);
            x.points.push_back(std::move(point));
        }
        x.dropped_intermediate = get<std::uint32_t>(b, p);
        e.payload = std::move(x);
        break;
    }
    case 19: {
        KernelExit x;
        x.exit_code = get<std::int32_t>(b, p);
        x.last_completed_window = get<std::uint64_t>(b, p);
        x.reason = get_string(b, p);
        e.payload = std::move(x);
        break;
    }
    default:
        throw std::runtime_error("unknown event payload kind");
    }
    if (p != b.size())
        throw std::runtime_error("event record has trailing data");
    return e;
}
// Advance offset only after framing, CRC, and payload validation succeed.
bool read_record(std::ifstream& in, Event& event, std::uint64_t& offset) {
    std::array<char, 8> m{};
    in.read(m.data(), m.size());
    if (in.gcount() != static_cast<std::streamsize>(m.size()))
        return false;
    if (m != magic)
        throw std::runtime_error("invalid event log magic");
    Bytes header(8);
    in.read(reinterpret_cast<char*>(header.data()), header.size());
    if (in.gcount() != 8)
        return false;
    std::size_t p = 0;
    const auto size = get<std::uint32_t>(header, p);
    const auto expected_crc = get<std::uint32_t>(header, p);
    if (size > kMaxRecordBytes)
        return false; // oversized length is a dropped tail, not a hard error
    Bytes body(size);
    in.read(reinterpret_cast<char*>(body.data()), size);
    if (in.gcount() != static_cast<std::streamsize>(size) || crc32(body) != expected_crc)
        return false;
    event = decode(body);
    offset += 16 + size;
    return true;
}
std::filesystem::path salvage_path(const std::filesystem::path& path, std::uint64_t valid_end) {
    const auto base = path.string() + ".corrupt-" + std::to_string(valid_end);
    if (!std::filesystem::exists(base))
        return base;
    for (unsigned n = 1; n < 10000; ++n) {
        const auto candidate = base + "-" + std::to_string(n);
        if (!std::filesystem::exists(candidate))
            return candidate;
    }
    throw std::runtime_error("too many event log salvage files at this offset");
}

} // namespace

class EventLogWriter::Impl {
public:
    explicit Impl(const std::filesystem::path& path) {
        if (std::filesystem::exists(path)) {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                throw std::runtime_error("cannot open event log for recovery");
            std::uint64_t valid_end = 0;
            Event event;
            while (read_record(in, event, valid_end)) {
                last = event.seq;
                has_last = true;
            }
            in.close();
            const auto file_size = std::filesystem::file_size(path);
            if (file_size > valid_end) {
                const auto salvage = salvage_path(path, valid_end);
                {
                    std::ifstream src(path, std::ios::binary);
                    src.seekg(static_cast<std::streamoff>(valid_end));
                    std::ofstream dst(salvage, std::ios::binary);
                    if (!src || !dst || !(dst << src.rdbuf()))
                        throw std::runtime_error("cannot salvage event log tail");
                }
                static std::once_flag warn;
                std::call_once(warn, [&] {
                    std::cerr << "warning: event log truncated; dropped tail saved to " << salvage
                              << "\n";
                });
            }
            std::filesystem::resize_file(path, valid_end);
        }
        stream.open(path, std::ios::binary | std::ios::app);
        if (!stream)
            throw std::runtime_error("cannot open event log for append");
    }
    std::ofstream stream;
    // Retain serialization capacity between records; framing and per-record flush stay unchanged.
    Bytes body;
    Bytes framing;
    std::uint64_t last{};
    bool has_last{};
};
EventLogWriter::EventLogWriter(const std::filesystem::path& p) : impl_(std::make_unique<Impl>(p)) {}
EventLogWriter::~EventLogWriter() {
    try {
        close();
    } catch (...) {
    }
}
void EventLogWriter::append(const Event& event) {
    if (!impl_ || !impl_->stream.is_open() || !impl_->stream)
        throw std::runtime_error("event log is closed");
    if (impl_->has_last && event.seq <= impl_->last)
        throw std::invalid_argument("event seq must increase");
    auto& b = impl_->body;
    encode(event, b);
    if (b.size() > kMaxRecordBytes)
        throw std::length_error("event record too large");
    impl_->stream.write(magic.data(), magic.size());
    auto& n = impl_->framing;
    n.clear();
    put(n, static_cast<std::uint32_t>(b.size()));
    put(n, crc32(b));
    impl_->stream.write(reinterpret_cast<const char*>(n.data()), n.size());
    impl_->stream.write(reinterpret_cast<const char*>(b.data()),
                        static_cast<std::streamsize>(b.size()));
    impl_->stream.flush();
    if (!impl_->stream)
        throw std::runtime_error("failed writing event log");
    impl_->last = event.seq;
    impl_->has_last = true;
}
void EventLogWriter::close() {
    if (impl_ && impl_->stream.is_open()) {
        impl_->stream.flush();
        impl_->stream.close();
    }
}
EventLogReader::EventLogReader(std::filesystem::path p) : path_(std::move(p)) {}
std::vector<Event> EventLogReader::read_from(std::uint64_t seq, std::uint64_t* next_offset) const {
    std::vector<Event> result;
    // Preserve the caller's cursor if traversal or event collection throws.
    auto offset = next_offset ? *next_offset : 0;
    for_each(seq, &offset, [&](const Event& event) {
        result.push_back(event);
        return true;
    });
    if (next_offset)
        *next_offset = offset;
    return result;
}
void EventLogReader::for_each(std::uint64_t seq,
                              std::uint64_t* next_offset,
                              const std::function<bool(const Event&)>& fn) const {
    traverse(seq, next_offset, fn, CursorCache::retain);
}
std::optional<KernelExit> EventLogReader::last_kernel_exit() const {
    std::optional<KernelExit> result;
    traverse(
        0,
        nullptr,
        [&](const Event& event) {
            if (const auto* exit = std::get_if<KernelExit>(&event.payload))
                result = *exit;
            return true;
        },
        CursorCache::bypass);
    return result;
}
void EventLogReader::traverse(std::uint64_t seq,
                              std::uint64_t* next_offset,
                              const std::function<bool(const Event&)>& fn,
                              CursorCache cache) const {
    std::ifstream in(path_, std::ios::binary);
    if (!in) {
        if (!std::filesystem::exists(path_)) {
            if (next_offset)
                *next_offset = 0;
            return;
        }
        throw std::runtime_error("cannot open event log");
    }
    std::uint64_t offset = 0;
    // Completion scans always start at zero. They neither validate a supplied
    // cursor nor grow the per-record boundary cache, keeping scan storage bounded.
    if (cache == CursorCache::retain) {
        const auto file_size = std::filesystem::file_size(path_);
        if (!boundaries_.empty() && file_size < *boundaries_.rbegin())
            boundaries_ = {0};
        const auto requested = next_offset ? *next_offset : 0;
        if (requested != 0 && !boundaries_.contains(requested)) {
            Event event;
            while (offset < requested && read_record(in, event, offset))
                boundaries_.insert(offset);
            in.clear();
        }
        offset = boundaries_.contains(requested) && requested <= std::filesystem::file_size(path_)
                     ? requested
                     : 0;
    }
    in.seekg(static_cast<std::streamoff>(offset));
    Event event;
    while (read_record(in, event, offset)) {
        if (cache == CursorCache::retain)
            boundaries_.insert(offset);
        if (next_offset)
            *next_offset = offset;
        if (event.seq >= seq && !fn(event))
            return;
    }
    if (next_offset)
        *next_offset = offset;
}
} // namespace chipcae::io
