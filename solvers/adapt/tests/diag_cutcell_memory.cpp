#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "cutcell_fine_operator.hpp"
#include "cutcell_memory_ledger.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <limits>
#include <new>
#include <numeric>
#include <sstream>

namespace ledger = chipcae::adapt::cutcell::detail;
using namespace package_study;
namespace {
using Allocation = ledger::DiagnosticAllocation;
thread_local bool allocation_hook_busy = false;
void* allocate(std::size_t bytes, std::size_t alignment) {
    alignment = std::max(alignment, alignof(Allocation));
    if ((alignment & (alignment - 1)) != 0 ||
        alignment > std::numeric_limits<std::size_t>::max() - sizeof(Allocation))
        throw std::bad_alloc();
    const auto extra = sizeof(Allocation) + alignment - 1;
    const auto payload = std::max<std::size_t>(bytes, 1);
    if (payload > std::numeric_limits<std::size_t>::max() - extra)
        throw std::bad_alloc();
    auto* raw = std::malloc(payload + extra);
    if (!raw)
        throw std::bad_alloc();
    const auto first = reinterpret_cast<std::uintptr_t>(raw) + sizeof(Allocation);
    const auto address = (first + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
    auto* header = reinterpret_cast<Allocation*>(address - sizeof(Allocation));
    const bool tracked = !allocation_hook_busy;
    ::new (header)
        Allocation{raw, bytes, payload + extra - bytes, ledger::memory_category(), tracked};
    if (tracked) {
        allocation_hook_busy = true;
        ledger::memory_wrapper_add(header->overhead);
        ledger::memory_ledger().add(header->category, bytes);
        ledger::memory_ledger().add(ledger::MemCategory::Other, header->overhead);
        ledger::memory_allocation_event(bytes);
        allocation_hook_busy = false;
    }
    return reinterpret_cast<void*>(address);
}
void release(void* pointer) noexcept {
    if (!pointer)
        return;
    auto* header = reinterpret_cast<Allocation*>(reinterpret_cast<std::uintptr_t>(pointer) -
                                                 sizeof(Allocation));
    if (header->tracked) {
        const bool prior = allocation_hook_busy;
        allocation_hook_busy = true;
        ledger::memory_deallocation_event(header->bytes);
        ledger::memory_ledger().sub(header->category, header->bytes);
        ledger::memory_ledger().sub(ledger::MemCategory::Other, header->overhead);
        ledger::memory_wrapper_sub(header->overhead);
        allocation_hook_busy = prior;
    }
    std::free(header->raw);
}
void calibration() {
    const auto before = ledger::memory_ledger().current;
    {
        ledger::MemScope scope(ledger::MemCategory::HeatMatrix);
        std::vector<double> values(1024, 1.25);
        const auto expected = values.capacity() * sizeof(double);
        const auto actual = ledger::memory_ledger().current[2] - before[2];
        {
            ledger::MemScope logging(ledger::MemCategory::Other);
            std::cout << "ledger_calibration expected_capacity_bytes=" << expected
                      << " measured_bytes=" << actual << std::endl;
        }
        test::require(actual == expected, "allocation ledger misses vector capacity bytes");
        test::require(std::abs(values.back() - 1.25) < 1e-15, "calibration vector contents");
        auto* aligned = ::operator new(37, std::align_val_t{64});
        test::require(reinterpret_cast<std::uintptr_t>(aligned) % 64 == 0,
                      "portable aligned allocation");
        ::operator delete(aligned, std::align_val_t{64});
    }
    test::require(ledger::memory_ledger().current[2] == before[2],
                  "ledger lifetime does not balance");
}
std::string setting(const char* name, const char* fallback) {
    std::string value = std::getenv(name) ? std::getenv(name) : fallback;
    for (auto& c : value)
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    return value;
}
std::pair<std::vector<std::vector<Request>>, std::size_t> marking_history() {
    ledger::MemScope scope(ledger::MemCategory::TransferHistory);
    const auto* path = std::getenv("CHIPCAE_CUTCELL_MEMORY_MARKS");
    test::require(path, "gate memory replay requires a generated coupled marking log");
    std::ifstream input(path);
    test::require(bool(input), "cannot open gate marking log");
    std::vector<std::vector<Request>> marks;
    std::size_t last = 0;
    std::string line;
    while (std::getline(input, line)) {
        if (line.starts_with("coupled_compare path=ADAPTIVE L="))
            last = std::stoul(line.substr(line.find(" L=") + 3));
        if (line.starts_with("coupled_compare_marks L=")) {
            const auto level = std::stoul(line.substr(line.find(" L=") + 3));
            if (marks.size() <= level)
                marks.resize(level + 1);
            std::istringstream ids(line.substr(line.find(" ids=") + 5));
            std::uint64_t id{};
            while (ids >> id)
                marks[level].push_back({id, Split::Octree});
        }
    }
    test::require(last >= 2 && marks.size() >= last,
                  "gate replay lacks completed three-level history");
    for (std::size_t i = 0; i < last; ++i)
        test::require(!marks[i].empty(), "missing gate replay marks");
    return {std::move(marks), last};
}
Mesh build(const Fixture& f) {
    auto mesh = build_mesh(f.background, f.geometry);
    test::require(bool(mesh), mesh.error.c_str());
    return std::move(*mesh.value);
}
void refine(Fixture& f, std::span<const Request> requests) {
    const auto result = f.background.refine(requests);
    test::require(bool(result), result.error.c_str());
}
void structure_oracle(const k2::Solution& state, k2::detail::FineOperator mode) {
    const auto& system = *state.system;
    const auto csr = sizeof(std::size_t) *
                         (system.matrix.offsets.capacity() + system.matrix.columns.capacity()) +
                     sizeof(double) * system.matrix.values.capacity();
    std::uint64_t cells = 0;
    for (const auto& cell : system.cells)
        cells += sizeof(std::size_t) * cell.ids.capacity() +
                 sizeof(double) *
                     (cell.projection.entries.capacity() + cell.polynomial_dofs.entries.capacity());
    const auto measured_csr = ledger::memory_ledger().current[3];
    const auto measured_cells = ledger::memory_ledger().current[4];
    std::cout << "ledger_structure_oracle csr_capacity_bytes=" << csr
              << " measured_MechanicsCsr=" << measured_csr << " cell_capacity_bytes=" << cells
              << " measured_CellOperators=" << measured_cells << std::endl;
    test::require(mode == k2::detail::FineOperator::CellPacked || measured_csr >= csr,
                  "ledger classification misses live mechanics CSR capacity");
    test::require(measured_cells >= cells,
                  "ledger classification misses live cell operator capacity");
}
void report(const std::string& kind,
            const std::string& mode,
            const Mesh& mesh,
            const Solution& mechanics,
            const std::array<double, kQoiCount>& qoi,
            const std::array<double, kQoiCount>& eta,
            double seconds) {
    ledger::record_memory_rss();
    test::require(ledger::memory_rss_valid(), "RSS ledger observation failed");
    const auto rss = process_peak_rss_mib();
    test::require(bool(rss) && *rss.value < 15360, "memory diagnostic peak RSS guard");
    const auto observed = ledger::memory_rss_peak_snapshot();
    const auto requested = ledger::memory_request_peak_snapshot();
    const auto category_peak = ledger::memory_ledger().peak;
    test::require(std::accumulate(observed.bytes.begin(), observed.bytes.end(), std::uint64_t{0}) ==
                          observed.total &&
                      std::accumulate(requested.bytes.begin(),
                                      requested.bytes.end(),
                                      std::uint64_t{0}) == requested.total,
                  "simultaneous memory snapshot does not reconcile");
    const auto allocations = ledger::memory_allocation_count(),
               samples = ledger::memory_rss_sample_count();
    ledger::freeze_memory_snapshots();
    constexpr std::array<const char*, 12> names{"Geometry",
                                                "Octree",
                                                "HeatMatrix",
                                                "MechanicsCsr",
                                                "CellOperators",
                                                "PmgCoarse",
                                                "AmgLevels",
                                                "KrylovVectors",
                                                "DwrDual",
                                                "Enrichment",
                                                "TransferHistory",
                                                "Other"};
    const auto rss_bytes = *rss.value * 1048576;
    std::cout << std::setprecision(17) << "memory_case kind=" << kind << " operator=" << mode
              << " cells=" << mesh.cells.size() << " DOF=" << mechanics.free_dofs.size()
              << " QT=" << qoi[0] << " Qwarp=" << qoi[1] << " Qtrac=" << qoi[2] << " eta=" << eta[0]
              << '/' << eta[1] << '/' << eta[2]
              << " DWR_measured=" << (kind == "GATE" || kind == "UNIFORM_FULL")
              << " iterations=" << mechanics.iterations
              << " residual=" << mechanics.relative_residual << " peakMiB=" << *rss.value
              << " seconds=" << seconds << std::endl;
    for (std::size_t i = 0; i < names.size(); ++i)
        std::cout << "memory_category name=" << names[i]
                  << " bytes_at_RSS_observation=" << observed.bytes[i]
                  << " percent_of_tracked_capacity="
                  << 100. * static_cast<double>(observed.bytes[i]) /
                         static_cast<double>(observed.total)
                  << " capacity_to_RSS_percent="
                  << 100. * static_cast<double>(observed.bytes[i]) / static_cast<double>(rss_bytes)
                  << " category_independent_peak=" << category_peak[i]
                  << " bytes_at_live_allocation_peak=" << requested.bytes[i] << std::endl;
    const auto remainder =
        static_cast<std::int64_t>(rss_bytes) - static_cast<std::int64_t>(observed.total);
    std::cout << "memory_reconcile process_peak_RSS_bytes=" << rss_bytes
              << " RSS_observation_MiB=" << observed.rss_mib
              << " tracked_bytes_at_observation=" << observed.total
              << " RSS_minus_tracked_capacity_bytes=" << remainder << " phase=" << observed.phase
              << " net_gap_percent_of_RSS="
              << 100. * static_cast<double>(remainder) / static_cast<double>(rss_bytes)
              << " seconds_at_observation=" << observed.seconds
              << " wrapper_overhead_in_Other=" << observed.wrapper_overhead
              << " live_allocation_peak_bytes=" << requested.total
              << " live_peak_phase=" << requested.phase << " allocations=" << allocations
              << " RSS_samples=" << samples
              << " snapshot=first_allocation_or_free_observing_new_RSS_HWM_MiB"
              << " unclassified_resident_and_nonresident_capacity=not_separately_measured"
              << std::endl;
}
void run_case(const std::string& kind, const std::string& mode_name) {
    const auto available = k2::detail::available_memory_mib();
    test::require(bool(available) && *available.value >= 4096,
                  "memory diagnostic requires4GiB available before start");
    const auto started = std::chrono::steady_clock::now();
    const auto mode = mode_name == "ASSEMBLED" ? k2::detail::FineOperator::Assembled
                                               : k2::detail::FineOperator::CellPacked;
    ledger::memory_phase("fixture-and-background");
    Fixture f;
    Mesh mesh;
    std::vector<double> warm_heat, warm_mechanics;
    if (kind == "GATE") {
        const auto [marks, last] = marking_history();
        for (std::size_t i = 0; i + 1 < last; ++i)
            refine(f, marks[i]);
        ledger::memory_phase("gate-previous-primal");
        auto previous = build(f);
        auto old_heat = solve_heat(previous, f.heat);
        test::require(bool(old_heat), old_heat.error.c_str());
        auto old_problem = f.mechanics;
        test::require(bool(set_temperature(previous, *old_heat.value, 293.15, old_problem)),
                      "old temperature");
        auto old_mechanics = k2::detail::mechanics_state_with(previous, old_problem, mode);
        test::require(bool(old_mechanics), old_mechanics.error.c_str());
        refine(f, marks[last - 1]);
        mesh = build(f);
        ledger::memory_phase("gate-transfer-history");
        auto h = transfer(previous, *old_heat.value, mesh);
        auto m = transfer(previous, *old_mechanics.value, mesh);
        test::require(bool(h) && bool(m), "gate warm transfer failed");
        warm_heat = std::move(*h.value);
        warm_mechanics = std::move(*m.value);
        old_heat = {};
        old_mechanics = {};
        previous = {};
        std::cout << "memory_gate_replay last_completed_level=" << last
                  << " previous_primal_released_before_target_assembly=1 "
                     "full_earlier_history=not_replayed"
                  << std::endl;
    } else {
        if (kind == "UNIFORM" || kind == "UNIFORM_FULL")
            for (unsigned level = 0; level < 2; ++level) {
                std::vector<Request> requests;
                for (const auto& leaf : f.background.leaves())
                    requests.push_back({leaf.id, Split::Octree});
                refine(f, requests);
            }
        mesh = build(f);
    }
    ledger::memory_phase("target-heat");
    const auto heat = solve_heat(mesh, f.heat, warm_heat);
    test::require(bool(heat), heat.error.c_str());
    test::require(bool(set_temperature(mesh, *heat.value, 293.15, f.mechanics)),
                  "target temperature");
    ledger::memory_phase("target-mechanical-primal");
    const auto mechanics =
        k2::detail::mechanics_state_with(mesh, f.mechanics, mode, warm_mechanics);
    test::require(bool(mechanics), mechanics.error.c_str());
    structure_oracle(*mechanics.value->field.quadratic, mode);
    std::array<double, kQoiCount> eta{};
    ledger::memory_phase("target-QoI-loads");
    const auto qoi = quantities(mesh,
                                f.heat,
                                f.mechanics,
                                *heat.value,
                                *mechanics.value,
                                293.15,
                                &*f.options.traction_restriction);
    test::require(bool(qoi), qoi.error.c_str());
    if (kind == "GATE" || kind == "UNIFORM_FULL") {
        ledger::memory_phase("target-coupled-DWR-and-enrichment");
        const auto dwr = k2::goal_estimates_state(
            mesh, f.heat, f.mechanics, *heat.value, *mechanics.value->field.quadratic, *qoi.value);
        test::require(bool(dwr), dwr.error.c_str());
        for (std::size_t goal = 0; goal < kQoiCount; ++goal)
            eta[goal] = dwr.value->goal[goal].eta;
    }
    const auto seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    report(kind, mode_name, mesh, *mechanics.value, qoi.value->value, eta, seconds);
    test::require(seconds < 600, "memory diagnostic exceeded ten-minute run budget");
}
} // namespace

void* operator new(std::size_t n) {
    return allocate(n, alignof(std::max_align_t));
}
void* operator new[](std::size_t n) {
    return allocate(n, alignof(std::max_align_t));
}
void* operator new(std::size_t n, std::align_val_t a) {
    return allocate(n, static_cast<std::size_t>(a));
}
void* operator new[](std::size_t n, std::align_val_t a) {
    return allocate(n, static_cast<std::size_t>(a));
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    try {
        return allocate(n, alignof(std::max_align_t));
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    try {
        return allocate(n, alignof(std::max_align_t));
    } catch (...) {
        return nullptr;
    }
}
void* operator new(std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept {
    try {
        return allocate(n, static_cast<std::size_t>(a));
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept {
    try {
        return allocate(n, static_cast<std::size_t>(a));
    } catch (...) {
        return nullptr;
    }
}
void operator delete(void* p) noexcept {
    release(p);
}
void operator delete[](void* p) noexcept {
    release(p);
}
void operator delete(void* p, std::size_t) noexcept {
    release(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    release(p);
}
void operator delete(void* p, std::align_val_t) noexcept {
    release(p);
}
void operator delete[](void* p, std::align_val_t) noexcept {
    release(p);
}
void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
    release(p);
}
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept {
    release(p);
}
void operator delete(void* p, const std::nothrow_t&) noexcept {
    release(p);
}
void operator delete[](void* p, const std::nothrow_t&) noexcept {
    release(p);
}
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept {
    release(p);
}
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept {
    release(p);
}

int main() {
    try {
        calibration();
        const auto kind = setting("CHIPCAE_CUTCELL_MEMORY_CASE", "CALIBRATION");
        const auto mode = setting("CHIPCAE_CUTCELL_MEMORY_OPERATOR", "ASSEMBLED");
        test::require(kind == "CALIBRATION" || kind == "SMOKE" || kind == "UNIFORM" ||
                          kind == "UNIFORM_FULL" || kind == "GATE",
                      "unknown memory diagnostic case");
        test::require(mode == "ASSEMBLED" || mode == "CELLPACKED", "unknown memory operator");
        if (kind != "CALIBRATION")
            run_case(kind, mode);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
