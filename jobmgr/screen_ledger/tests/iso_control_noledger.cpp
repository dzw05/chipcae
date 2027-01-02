#include "iso_control_noledger.hpp"

#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"

#include <unistd.h>
using namespace chipcae::screen;
bool iso_control_noledger(int fd) {
    std::string raw;
    char buf[4096];
    for (ssize_t n; (n = read(fd, buf, sizeof(buf))) > 0;)
        raw.append(buf, static_cast<std::size_t>(n));
    const auto m = parse_strict(raw);
    if (text(m, "schema") != "screen/1")
        return false;
    for (const auto* key : {"intent", "request", "native_input"}) {
        const auto bytes =
            std::string(key) == "native_input" ? "native_bytes" : std::string(key) + "_bytes";
        if (chipcae::jobmgr::sha256_hex(text(m, bytes)) != text(m, std::string(key) + "_sha256"))
            return false;
    }
    return true;
}
