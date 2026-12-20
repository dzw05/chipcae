// SPDX-License-Identifier: Apache-2.0
#include "screen_mapping_gate/checker.hpp"

#include <bit>
#include <limits>
#include <stdexcept>
#include <string_view>
namespace screen_mapping_gate {
namespace {
void number(std::string& out, std::uint64_t v) {
    for (unsigned i = 0; i < 8; ++i)
        out.push_back(static_cast<char>((v >> (i * 8)) & 255));
}
void string(std::string& out, const std::string& v) {
    number(out, v.size());
    out += v;
}
struct Reader {
    std::string_view in;
    std::size_t at{};
    std::uint64_t number() {
        if (in.size() - at < 8)
            throw std::invalid_argument("truncated exchange");
        std::uint64_t v = 0;
        for (unsigned i = 0; i < 8; ++i)
            v |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[at++])) << (i * 8);
        return v;
    }
    std::string string() {
        auto n = number();
        if (n > in.size() - at)
            throw std::invalid_argument("invalid exchange length");
        std::string v(in.substr(at, static_cast<std::size_t>(n)));
        at += static_cast<std::size_t>(n);
        return v;
    }
};
} // namespace
std::string serialize_report(const Report& r) {
    std::string out = "SMGR/1";
    number(out, r.checks.size());
    for (const auto& c : r.checks) {
        string(out, c.check_id);
        string(out, c.object_id);
        number(out, static_cast<std::uint64_t>(c.status));
        number(out, std::bit_cast<std::uint64_t>(c.value));
        string(out, c.unit);
        string(out, c.reason);
    }
    return out;
}
Report deserialize_report(const std::string& bytes) {
    if (!bytes.starts_with("SMGR/1"))
        throw std::invalid_argument("unknown report schema");
    Reader in{bytes, 6};
    auto n = in.number();
    if (n > (bytes.size() - in.at) / 48)
        throw std::invalid_argument("invalid report count");
    Report r;
    r.checks.reserve(static_cast<std::size_t>(n));
    for (std::uint64_t i = 0; i < n; ++i) {
        Check c;
        c.check_id = in.string();
        c.object_id = in.string();
        auto status = in.number();
        if (status > 2)
            throw std::invalid_argument("invalid status");
        c.status = static_cast<Status>(status);
        c.value = std::bit_cast<double>(in.number());
        c.unit = in.string();
        c.reason = in.string();
        r.checks.push_back(std::move(c));
    }
    if (in.at != bytes.size())
        throw std::invalid_argument("trailing exchange bytes");
    return r;
}
} // namespace screen_mapping_gate
