#include <array>
#include <chipcae/screen_sources/v1.hpp>
#include <fcntl.h>
#include <fstream>
#include <openssl/evp.h>
#include <set>
#include <unistd.h>
namespace chipcae::screen_sources::v1 {
std::string digest(std::string_view bytes) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> hash{};
    unsigned int n = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), hash.data(), &n, EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("digest unavailable");
    std::string out;
    for (unsigned int i = 0; i < n; ++i) {
        out += "0123456789abcdef"[hash[i] >> 4];
        out += "0123456789abcdef"[hash[i] & 15];
    }
    return out;
}
Object persist(Object& map, const Object& r, const std::filesystem::path& directory) {
    if (r.contains("fixture_fault"))
        return failure("UNSUPPORTED", "/", "fixture injection belongs to test bridge");
    auto name = r.at("path").as<std::string>();
    if (name.empty() || std::filesystem::path(name).filename() != name)
        return failure("INVALID_INPUT", "/", "logical filename required");
    auto path = directory / name;
    if (r.at("op") == "save_map") {
        Object envelope;
        envelope["version"] = "screen-map/1";
        envelope["map"] = map;
        envelope["sha256"] = digest(map.to_string());
        auto bytes = envelope.to_string();
        auto tmp = path;
        tmp += ".tmp";
        int fd = ::open(tmp.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (fd < 0)
            return failure("IO_ERROR", "/", "temporary map open failed");
        bool ok = true;
        std::size_t offset = 0;
        while (offset < bytes.size()) {
            auto n = ::write(fd, bytes.data() + offset, bytes.size() - offset);
            if (n <= 0) {
                ok = false;
                break;
            }
            offset += static_cast<std::size_t>(n);
        }
        ok = ok && ::fsync(fd) == 0;
        if (::close(fd) != 0)
            ok = false;
        if (ok) {
            std::error_code ec;
            std::filesystem::rename(tmp, path, ec);
            ok = !ec;
        }
        if (!ok) {
            std::filesystem::remove(tmp);
            return failure("IO_ERROR", "/", "write, sync or atomic replace failed");
        }
    } else {
        std::ifstream input(path);
        if (!input)
            return failure("IO_ERROR", "/", "map not readable");
        auto envelope = Object::parse(input);
        if (envelope.at("version") != "screen-map/1")
            return failure("UNSUPPORTED", "/", "unknown map version");
        auto candidate = envelope.at("map");
        if (digest(candidate.to_string()) != envelope.at("sha256").as<std::string>())
            return failure("INTEGRITY_FAILED", "/", "map digest mismatch");
        std::set<std::string> keys, ids;
        for (const auto& rec : candidate.at("records").array_range())
            if (!ids.insert(rec.at("id").as<std::string>()).second ||
                (rec.at("active").as<bool>() && !keys.insert(rec.at("source").to_string()).second))
                return failure("CONFLICT", "/", "duplicate map record");
        map = candidate;
    }
    Object out;
    out["ok"] = true;
    Object identity;
    for (const auto& rec : map.at("records").array_range())
        if (rec.at("active").as<bool>())
            identity[rec.at("source").at("source_id").as<std::string>()] = rec.at("id");
    out["identity"] = identity;
    return out;
}
} // namespace chipcae::screen_sources::v1
