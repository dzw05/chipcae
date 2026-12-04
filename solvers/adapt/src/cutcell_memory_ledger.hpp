#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace chipcae::adapt::cutcell::detail {
enum class MemCategory {
    Geometry,
    Octree,
    HeatMatrix,
    MechanicsCsr,
    CellOperators,
    PmgCoarse,
    AmgLevels,
    KrylovVectors,
    DwrDual,
    Enrichment,
    TransferHistory,
    Other
};
struct MemoryLedger {
    std::array<std::uint64_t, 12> current{}, peak{};
    void add(MemCategory, std::uint64_t bytes);
    void sub(MemCategory, std::uint64_t bytes);
};
MemoryLedger& memory_ledger();
class MemScope {
public:
    explicit MemScope(MemCategory);
    ~MemScope();
    MemScope(const MemScope&) = delete;
    MemScope& operator=(const MemScope&) = delete;

private:
    MemCategory previous_;
};
struct MemorySnapshot {
    std::array<std::uint64_t, 12> bytes{};
    std::uint64_t total{}, wrapper_overhead{}, rss_mib{};
    const char* phase{"startup"};
    double seconds{};
};
struct alignas(std::max_align_t) DiagnosticAllocation {
    void* raw;
    std::size_t bytes, overhead;
    MemCategory category;
    bool tracked;
};
struct MemoryTrackingState {
    std::uint64_t total{}, overhead{}, sampled_request_peak{}, allocations{}, rss_samples{};
    const char* phase{"startup"};
    MemorySnapshot rss_peak, request_peak;
    bool rss_valid{true}, frozen{}, pending_rss{};
};
MemCategory memory_category();
void memory_phase(const char*);
void memory_wrapper_add(std::uint64_t);
void memory_wrapper_sub(std::uint64_t);
void record_memory_rss();
void memory_allocation_event(std::size_t);
void memory_deallocation_event(std::size_t);
std::uint64_t memory_allocation_count();
std::uint64_t memory_rss_sample_count();
bool memory_rss_valid();
MemorySnapshot memory_rss_peak_snapshot();
MemorySnapshot memory_request_peak_snapshot();
void freeze_memory_snapshots();
} // namespace chipcae::adapt::cutcell::detail
