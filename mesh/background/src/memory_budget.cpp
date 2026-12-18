#include "chipcae/mesh/background/memory_budget.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string_view>

#if defined(__linux__)
#include <filesystem>
#include <fstream>
#include <sstream>
#elif defined(__APPLE__)
#include <mach/mach.h>
#endif

namespace chipcae::mesh {
namespace {
using Bytes = std::optional<std::uint64_t>;

Bytes decimal(std::string_view text) {
    std::uint64_t value{};
    const auto end = text.data() + text.size();
    const auto [next, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || next != end)
        return std::nullopt;
    return value;
}

#if defined(__linux__) || defined(__APPLE__)
Bytes scaled_bytes(std::uint64_t count, std::uint64_t unit) {
    if (!unit || count > std::numeric_limits<std::uint64_t>::max() / unit)
        return std::nullopt;
    return count * unit;
}
#endif

#if defined(__linux__)
Bytes mem_available() {
    std::ifstream input("/proc/meminfo");
    std::string line;
    while (std::getline(input, line)) {
        if (!line.starts_with("MemAvailable:"))
            continue;
        std::istringstream fields(line);
        std::string key, count, unit;
        if (!(fields >> key >> count >> unit) || key != "MemAvailable:" || unit != "kB")
            return std::nullopt;
        const auto kib = decimal(count);
        return kib ? scaled_bytes(*kib, 1024) : std::nullopt;
    }
    return std::nullopt;
}

Bytes cgroup_remaining() {
    std::ifstream membership("/proc/self/cgroup");
    std::string line;
    while (std::getline(membership, line)) {
        if (!line.starts_with("0::/"))
            continue;
        const std::filesystem::path root("/sys/fs/cgroup");
        // In a cgroup namespace the mount may already be rooted at our group.
        const auto relative = std::filesystem::path(line.substr(3)).relative_path();
        const auto group = root / relative;
        std::error_code ec;
        const auto& dir = std::find(relative.begin(), relative.end(), "..") == relative.end() &&
                                  std::filesystem::is_directory(group, ec)
                              ? group
                              : root;
        std::string limit, used;
        if (!(std::ifstream(dir / "memory.max") >> limit) || limit == "max")
            return std::nullopt;
        if (!(std::ifstream(dir / "memory.current") >> used))
            return std::nullopt;
        const auto maximum = decimal(limit);
        const auto current = decimal(used);
        if (maximum && current)
            return *current >= *maximum ? 0 : *maximum - *current;
        break;
    }
    return std::nullopt;
}
#endif

Expected<Bytes> probe() {
    if (const auto* text = std::getenv("CHIPCAE_AVAILABLE_MEMORY_BYTES")) {
        const auto value = decimal(text);
        if (!value || !*value)
            return Error{"cell_budget", "invalid CHIPCAE_AVAILABLE_MEMORY_BYTES"};
        return value;
    }
#if defined(__linux__)
    const auto host = mem_available();
    const auto group = cgroup_remaining();
    if (host && group)
        return Bytes{std::min(*host, *group)};
    return host ? host : group;
#elif defined(__APPLE__)
    const auto host = mach_host_self();
    vm_statistics64_data_t stats{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    vm_size_t page_size{};
    const bool valid =
        host_page_size(host, &page_size) == KERN_SUCCESS &&
        host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&stats), &count) ==
            KERN_SUCCESS;
    mach_port_deallocate(mach_task_self(), host);
    if (valid)
        return scaled_bytes(static_cast<std::uint64_t>(stats.free_count) + stats.inactive_count +
                                stats.purgeable_count,
                            page_size);
    return Bytes{};
#else
    return Bytes{};
#endif
}
} // namespace

const MemoryBudgetModel& default_memory_budget_model() {
    // memory_budget/README.md §2: single-rank Hex27 + prism VEM peak RSS fit (bytes).
    static constexpr MemoryBudgetModel model{113730287.55963278, 41011.282735613015, 0.5};
    return model;
}

std::optional<std::uint64_t> available_memory_bytes() {
    const auto bytes = probe();
    return bytes ? bytes.value() : std::nullopt;
}

Expected<Index> derive_cell_budget(std::uint64_t available_bytes, const MemoryBudgetModel& model) {
    if (!std::isfinite(model.base_bytes) || model.base_bytes < 0 ||
        !std::isfinite(model.bytes_per_cell) || model.bytes_per_cell <= 0 ||
        !std::isfinite(model.safety) || model.safety <= 0 || model.safety > 1 || model.floor < 0)
        return Error{"cell_budget", "invalid memory budget model"};
    const auto remaining =
        static_cast<long double>(model.safety) * available_bytes - model.base_bytes;
    if (remaining <= 0)
        return model.floor;
    const auto cells = remaining / model.bytes_per_cell;
    constexpr auto limit = std::numeric_limits<Index>::max();
    if (cells >= static_cast<long double>(limit))
        return limit;
    return std::max(model.floor, static_cast<Index>(std::floor(cells)));
}

Expected<ResolvedCellBudget> resolve_cell_budget(std::optional<Index> explicit_budget,
                                                 bool thickness_levels) {
    if (explicit_budget)
        return ResolvedCellBudget{*explicit_budget, "explicit", std::nullopt};
    const auto& model = default_memory_budget_model();
    if (thickness_levels)
        return ResolvedCellBudget{model.floor, "floor", std::nullopt};
    const auto bytes = probe();
    if (!bytes)
        return bytes.error();
    if (!bytes.value())
        return ResolvedCellBudget{model.floor, "floor", std::nullopt};
    const auto budget = derive_cell_budget(*bytes.value(), model);
    if (!budget)
        return budget.error();
    return ResolvedCellBudget{budget.value(), "derived", bytes.value()};
}
} // namespace chipcae::mesh
