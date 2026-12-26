#pragma once
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace chipcae::screen {
struct ProcessIdentity {
    std::string starttime;
    std::string boot_id;
};
inline ProcessIdentity process_identity(long pid) {
#if defined(__linux__)
    std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
    std::string raw, value;
    std::getline(stat, raw);
    const auto end = raw.rfind(')');
    if (!stat || end == std::string::npos)
        throw std::runtime_error("process identity unavailable");
    std::istringstream fields(raw.substr(end + 2));
    for (unsigned field = 3; field <= 22; ++field)
        if (!(fields >> value))
            throw std::runtime_error("process stat truncated");
    if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos)
        throw std::runtime_error("process starttime invalid");
    std::ifstream boot("/proc/sys/kernel/random/boot_id");
    std::string boot_id;
    if (!std::getline(boot, boot_id) || boot_id.empty())
        throw std::runtime_error("boot identity unavailable");
    return {value, boot_id};
#else
    (void)pid;
    throw std::runtime_error("Linux process identity required");
#endif
}
} // namespace chipcae::screen
