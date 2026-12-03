#include "cutcell_memory_ledger.hpp"

#include "chipcae/adapt/stop.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <limits>

namespace chipcae::adapt::cutcell::detail {
namespace {
thread_local MemCategory category = MemCategory::Other;
MemoryTrackingState& state() {
    static MemoryTrackingState value;
    return value;
}
MemorySnapshot snapshot(std::uint64_t rss = 0) {
    static const auto started = std::chrono::steady_clock::now();
    return {memory_ledger().current,
            state().total,
            state().overhead,
            rss,
            state().phase,
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()};
}
std::size_t index(MemCategory value) {
    const auto i = static_cast<std::size_t>(value);
    if (i >= 12)
        std::terminate();
    return i;
}
} // namespace
MemoryLedger& memory_ledger() {
    static MemoryLedger ledger;
    return ledger;
}
void MemoryLedger::add(MemCategory value, std::uint64_t bytes) {
    const auto i = index(value);
    if (bytes > std::numeric_limits<std::uint64_t>::max() - current[i] ||
        bytes > std::numeric_limits<std::uint64_t>::max() - state().total)
        std::terminate();
    current[i] += bytes;
    peak[i] = std::max(peak[i], current[i]);
    state().total += bytes;
    if (!state().frozen && state().total > state().request_peak.total)
        state().request_peak = snapshot();
}
void MemoryLedger::sub(MemCategory value, std::uint64_t bytes) {
    const auto i = index(value);
    if (bytes > current[i] || bytes > state().total)
        std::terminate();
    current[i] -= bytes;
    state().total -= bytes;
}
MemCategory memory_category() {
    return category;
}
MemScope::MemScope(MemCategory value) : previous_(category) {
    category = value;
}
MemScope::~MemScope() {
    category = previous_;
}
void memory_phase(const char* value) {
    state().phase = value;
}
void memory_wrapper_add(std::uint64_t bytes) {
    if (bytes > std::numeric_limits<std::uint64_t>::max() - state().overhead)
        std::terminate();
    state().overhead += bytes;
}
void memory_wrapper_sub(std::uint64_t bytes) {
    if (bytes > state().overhead)
        std::terminate();
    state().overhead -= bytes;
}
void record_memory_rss() {
    if (state().frozen)
        return;
    ++state().rss_samples;
    const auto rss = process_peak_rss_mib();
    if (!rss) {
        state().rss_valid = false;
        return;
    }
    if (*rss.value > state().rss_peak.rss_mib)
        state().rss_peak = snapshot(*rss.value);
    if (state().total == state().request_peak.total)
        state().request_peak.rss_mib = *rss.value;
}
void memory_allocation_event(std::size_t bytes) {
    ++state().allocations;
    if (!state().frozen &&
        (bytes >= 4096 || state().request_peak.total > state().sampled_request_peak)) {
        record_memory_rss();
        state().sampled_request_peak = state().request_peak.total;
        state().pending_rss = true;
    }
}
void memory_deallocation_event(std::size_t bytes) {
    if (!state().frozen && (state().pending_rss || bytes >= 4096)) {
        record_memory_rss();
        state().pending_rss = false;
    }
}
std::uint64_t memory_allocation_count() {
    return state().allocations;
}
std::uint64_t memory_rss_sample_count() {
    return state().rss_samples;
}
bool memory_rss_valid() {
    return state().rss_valid;
}
MemorySnapshot memory_rss_peak_snapshot() {
    return state().rss_peak;
}
MemorySnapshot memory_request_peak_snapshot() {
    return state().request_peak;
}
void freeze_memory_snapshots() {
    state().frozen = true;
}
} // namespace chipcae::adapt::cutcell::detail
