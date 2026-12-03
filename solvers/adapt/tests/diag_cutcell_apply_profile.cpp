#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "cutcell_apply_profile.hpp"
#include "cutcell_fine_operator.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <limits>
#include <map>
#include <numeric>
#include <tuple>

using namespace package_study;
namespace profile = chipcae::adapt::cutcell::detail;
namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
void preflight() {
    const auto available = k2::detail::available_memory_mib();
    test::require(bool(available) && *available.value >= 4096,
                  "apply diagnostic requires4GiB available before start");
    std::cout << "apply_preflight availableMiB=" << *available.value << std::endl;
}
void uniform(Fixture& f, unsigned levels) {
    for (unsigned l = 0; l < levels; ++l) {
        std::vector<Request> requests;
        for (const auto& leaf : f.background.leaves())
            requests.push_back({leaf.id, Split::Octree});
        const auto refined = f.background.refine(requests);
        test::require(bool(refined), refined.error.c_str());
    }
}
double median(std::vector<double> values) {
    test::require(!values.empty(), "empty timing samples");
    std::sort(values.begin(), values.end());
    // Native/probe samples are odd; for the copy benchmark report the upper median.
    return values[values.size() / 2];
}
std::vector<double> input(std::size_t n) {
    std::vector<double> x(n);
    for (std::size_t i = 0; i < n; ++i)
        x[i] =
            std::sin(.017 * static_cast<double>(i)) + .25 * std::cos(.031 * static_cast<double>(i));
    return x;
}
double difference(std::span<const double> a, std::span<const double> b) {
    test::require(a.size() == b.size(), "apply comparison dimensions");
    double error = 0, scale = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        error = std::max(error, std::abs(a[i] - b[i]));
        scale = std::max(scale, std::abs(b[i]));
    }
    return scale > 0 ? error / scale : error;
}
std::vector<std::uint8_t> regular_cells(const Mesh& mesh) {
    std::vector<std::uint8_t> flags(mesh.cells.size());
    for (std::size_t e = 0; e < mesh.cells.size(); ++e)
        flags[e] = profile::regular_hexahedron(mesh, e) ? 1 : 0;
    return flags;
}
void checks(unsigned level) {
    preflight();
    const auto started = Clock::now();
    Fixture f;
    uniform(f, level);
    const auto mesh = build_mesh(f.background, f.geometry);
    test::require(bool(mesh), mesh.error.c_str());
    const auto heat = solve_heat(*mesh.value, f.heat);
    test::require(bool(heat), heat.error.c_str());
    test::require(bool(set_temperature(*mesh.value, *heat.value, 293.15, f.mechanics)),
                  "profile temperature");
    const auto assembled = k2::detail::mechanics_state_with(
        *mesh.value, f.mechanics, k2::detail::FineOperator::Assembled);
    test::require(bool(assembled), assembled.error.c_str());
    preflight();
    const auto packed = k2::detail::mechanics_state_with(
        *mesh.value, f.mechanics, k2::detail::FineOperator::CellPacked);
    test::require(bool(packed), packed.error.c_str());
    const auto& a = *assembled.value->field.quadratic;
    const auto& b = *packed.value->field.quadratic;
    test::require(a.system->free_indices == b.system->free_indices,
                  "operator free index sets differ");
    const auto x = input(a.free_dofs);
    const auto exact = a.system->matrix.multiply(x);
    const auto csr = profile::cg_direction_apply(a.system->matrix, x);
    test::require(bool(csr), csr.error.c_str());
    const auto y = k2::detail::apply_cell_packed(*b.system, x);
    test::require(bool(y), y.error.c_str());
    test::require(difference(*csr.value, exact) <= 1e-12 && difference(*y.value, exact) <= 1e-12,
                  "native CSR/packed Kx algebraic identity");
    const auto flags = regular_cells(*mesh.value);
    profile::apply_profile() = {};
    const auto probed = k2::detail::profile_cell_packed(*b.system, x, flags);
    test::require(bool(probed), probed.error.c_str());
    test::require(difference(*probed.value, exact) <= 1e-12, "phase probe changes Kx");
    const auto measured = profile::apply_profile();
    test::require(measured.applies == 1 &&
                      measured.cells_regular + measured.cells_cut == flags.size() &&
                      measured.seconds_recompute == 0 && measured.bytes_read > 0 &&
                      measured.bytes_written > 0,
                  "profile counters or cached-operator classification");
    auto no_regular = flags;
    std::fill(no_regular.begin(), no_regular.end(), 0);
    profile::apply_profile() = {};
    const auto fallback = k2::detail::profile_cell_packed(*b.system, x, no_regular);
    test::require(bool(fallback) && difference(*fallback.value, exact) <= 1e-12 &&
                      profile::apply_profile().cells_regular == 0 &&
                      profile::apply_profile().cells_cut == flags.size(),
                  "zero regular-cell fallback");
    test::require(
        !k2::detail::profile_cell_packed(*b.system, std::span(x).first(x.size() - 1), flags),
        "phase probe accepted invalid vector length");
    const auto q1 = quantities(*mesh.value,
                               f.heat,
                               f.mechanics,
                               *heat.value,
                               *assembled.value,
                               293.15,
                               &*f.options.traction_restriction);
    const auto q2 = quantities(*mesh.value,
                               f.heat,
                               f.mechanics,
                               *heat.value,
                               *packed.value,
                               293.15,
                               &*f.options.traction_restriction);
    test::require(bool(q1) && bool(q2), "profile QoI comparison failed");
    double q_error = 0;
    for (std::size_t q = 0; q < kQoiCount; ++q) {
        const auto delta = std::abs(q1.value->value[q] - q2.value->value[q]);
        q_error = std::max(q_error,
                           std::abs(q1.value->value[q]) > 0 ? delta / std::abs(q1.value->value[q])
                                                            : delta);
    }
    test::require(q_error <= 1e-9, "packed QoI relative difference exceeds1e-9");
    const auto rss = process_peak_rss_mib();
    test::require(bool(rss) && *rss.value < (level == 0 ? 2048U : 15360U),
                  "profile consistency RSS guard");
    test::require(elapsed(started) < (level == 0 ? 120 : 600), "apply comparison time guard");
    std::cout << std::setprecision(17) << "apply_checks level=" << level
              << " native_Kx_relative=" << difference(*y.value, exact)
              << " probe_Kx_relative=" << difference(*probed.value, exact)
              << " QoI_relative=" << q_error << " iterations_assembled=" << a.iterations
              << " iterations_packed=" << b.iterations << " peakMiB=" << *rss.value
              << " wall_seconds=" << elapsed(started) << " SharedRegular=not_implemented"
              << std::endl;
}

double copy_bandwidth() {
    preflight();
    constexpr std::size_t count = 256 * 1024 * 1024 / sizeof(double);
    std::vector<double> source(count), destination(count);
    for (std::size_t i = 0; i < count; ++i)
        source[i] = static_cast<double>(i % 997);
    std::vector<double> samples;
    volatile double checksum = 0;
    for (unsigned run = 0; run < 9; ++run) {
        const auto start = Clock::now();
        std::memcpy(destination.data(), source.data(), count * sizeof(double));
        std::atomic_thread_fence(std::memory_order_seq_cst);
        const double seconds = elapsed(start);
        checksum = destination[(static_cast<std::size_t>(run) * 104729) % count];
        if (run > 0)
            samples.push_back(seconds);
    }
    const auto seconds = median(samples);
    const auto bandwidth = 2. * static_cast<double>(count * sizeof(double)) / seconds;
    const auto rss = process_peak_rss_mib();
    test::require(bool(rss) && *rss.value < 15360, "copy benchmark RSS guard");
    std::cout << "copy_benchmark array_bytes=" << count * sizeof(double)
              << " arrays=2 samples=" << samples.size() << " median_seconds=" << seconds
              << " median_convention=upper_order_statistic"
              << " read_plus_write_bytes_per_second=" << bandwidth << " checksum=" << checksum
              << " peak_including_copy_MiB=" << *rss.value << std::endl;
    return bandwidth;
}
void regular_statistics(const Mesh& mesh,
                        const k2::System& system,
                        std::span<const std::uint8_t> flags) {
    // Quantized widths identify candidate groups only. A production cache must
    // verify relative geometry and a canonical local-DOF permutation before reuse.
    using Key = std::tuple<int, std::int64_t, std::int64_t, std::int64_t>;
    std::map<Key, std::pair<std::size_t, std::size_t>> groups;
    std::uint64_t regular_upper = 0, exceptional_upper = 0, nd_sum = 0, nd_squared = 0;
    for (std::size_t e = 0; e < flags.size(); ++e) {
        const auto nd = 3 * system.cells[e].ids.size();
        nd_sum += nd;
        nd_squared += nd * nd;
        const auto bytes = nd * (nd + 1) / 2 * sizeof(double);
        if (!flags[e]) {
            exceptional_upper += bytes;
            continue;
        }
        regular_upper += bytes;
        Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
        for (const auto v : mesh.cells[e].vertices)
            for (std::size_t d = 0; d < 3; ++d) {
                lo[d] = std::min(lo[d], mesh.vertices[v][d]);
                hi[d] = std::max(hi[d], mesh.vertices[v][d]);
            }
        const auto width = hi - lo;
        auto& group = groups[{mesh.cells[e].material,
                              std::llround(width[0] * 1e14),
                              std::llround(width[1] * 1e14),
                              std::llround(width[2] * 1e14)}];
        ++group.first;
        if (group.second != 0)
            test::require(group.second == bytes, "regular candidate group DOFs disagree");
        group.second = bytes;
    }
    std::uint64_t shared_regular_upper = 0;
    for (const auto& [key, group] : groups) {
        shared_regular_upper += group.second;
        const auto [material, x, y, z] = key;
        std::cout << "regular_candidate_group material=" << material << " hx=" << x / 1e14
                  << " hy=" << y / 1e14 << " hz=" << z / 1e14 << " cells=" << group.first
                  << " one_upper_bytes=" << group.second << std::endl;
    }
    const auto count = std::accumulate(flags.begin(), flags.end(), std::uint64_t{0});
    std::cout << "regular_statistics cells=" << flags.size() << " regular=" << count
              << " fraction=" << static_cast<double>(count) / flags.size()
              << " exceptional=" << flags.size() - count << " candidate_groups=" << groups.size()
              << " local_nd_sum=" << nd_sum << " local_nd_squared_sum=" << nd_squared
              << " regular_upper_bytes=" << regular_upper
              << " exceptional_upper_bytes=" << exceptional_upper
              << " planned_shared_regular_upper_bytes=" << shared_regular_upper
              << " planned_upper_capacity_saved=" << regular_upper - shared_regular_upper
              << " planned_RSS_saved=unmeasured" << std::endl;
}
void benchmark(bool packed) {
    preflight();
    const auto started = Clock::now();
    Fixture f;
    uniform(f, 2);
    const auto mesh = build_mesh(f.background, f.geometry);
    test::require(bool(mesh), mesh.error.c_str());
    const auto heat = solve_heat(*mesh.value, f.heat);
    test::require(bool(heat), heat.error.c_str());
    test::require(bool(set_temperature(*mesh.value, *heat.value, 293.15, f.mechanics)),
                  "benchmark temperature");
    const auto state = k2::detail::mechanics_state_with(
        *mesh.value,
        f.mechanics,
        packed ? k2::detail::FineOperator::CellPacked : k2::detail::FineOperator::Assembled);
    test::require(bool(state), state.error.c_str());
    const auto qoi = quantities(*mesh.value,
                                f.heat,
                                f.mechanics,
                                *heat.value,
                                *state.value,
                                293.15,
                                &*f.options.traction_restriction);
    test::require(bool(qoi), qoi.error.c_str());
    const auto forward_seconds = elapsed(started);
    const auto forward_rss = process_peak_rss_mib();
    test::require(bool(forward_rss) && *forward_rss.value < 15360, "native forward RSS guard");
    const auto& solution = *state.value->field.quadratic;
    const auto& system = *solution.system;
    const auto flags = regular_cells(*mesh.value);
    const auto x = input(solution.free_dofs);
    std::function<std::vector<double>(std::span<const double>)> apply;
    std::optional<k2::detail::FineAction> action;
    double setup_seconds = 0;
    std::uint64_t bytes_read = 0, bytes_written = 0, stream_bytes = 0;
    if (packed) {
        const auto before = Clock::now();
        action.emplace(k2::detail::fine_action(system));
        setup_seconds = elapsed(before);
        apply = action->multiply;
        const auto data = k2::detail::packed_data(system);
        test::require(bool(data) && !data->recompute, "expected cached CellPacked backend");
        const auto absent = std::numeric_limits<std::size_t>::max();
        for (const auto& cell : data->cells) {
            std::size_t k = 0;
            for (std::size_t i = 0; i < cell.indices.size(); ++i)
                for (std::size_t j = i; j < cell.indices.size(); ++j, ++k) {
                    bytes_read += 2 * sizeof(std::size_t);
                    if (cell.indices[i] == absent || cell.indices[j] == absent)
                        continue;
                    const auto contributions = cell.indices[i] == cell.indices[j] ? 1U : 2U;
                    bytes_read +=
                        sizeof(double) + contributions * (sizeof(double) + sizeof(long double));
                    bytes_written += contributions * sizeof(long double);
                }
            stream_bytes +=
                cell.upper.size() * sizeof(double) + cell.indices.size() * sizeof(std::size_t);
        }
        // Original apply returns a copied long-double vector, then converts to double.
        bytes_read += 2 * x.size() * sizeof(long double);
        bytes_written += x.size() * (2 * sizeof(long double) + sizeof(double));
        stream_bytes += x.size() * 2 * sizeof(double);
    } else {
        apply = [&system](std::span<const double> v) {
            auto result = profile::cg_direction_apply(system.matrix, v);
            test::require(bool(result), result.error.c_str());
            return std::move(*result.value);
        };
        const auto nnz = system.matrix.values.size();
        bytes_read =
            nnz * (sizeof(double) * 2 + sizeof(std::size_t)) + (x.size() + 1) * sizeof(std::size_t);
        bytes_written = x.size() * sizeof(double);
        stream_bytes = nnz * (sizeof(double) + sizeof(std::size_t)) +
                       (x.size() + 1) * sizeof(std::size_t) + x.size() * 2 * sizeof(double);
    }
    const auto reference = apply(x);
    if (!packed) {
        const auto exact = system.matrix.multiply(x);
        test::require(difference(reference, exact) <= 1e-12, "CG CSR vs compensated CSR identity");
    }
    std::vector<double> native, total, gather, gemv, recompute, unassigned;
    profile::ApplyProfile probe{};
    for (unsigned repeat = 0; repeat < 26; ++repeat) {
        auto before = Clock::now();
        const auto y = apply(x);
        const auto seconds = elapsed(before);
        test::require(difference(y, reference) == 0, "native apply is not deterministic");
        if (repeat)
            native.push_back(seconds);
        if (packed) {
            profile::apply_profile() = {};
            profile::apply_profile().seconds_smoother_setup = setup_seconds;
            const auto z = k2::detail::profile_cell_packed(system, x, flags);
            test::require(bool(z), z.error.c_str());
            test::require(difference(*z.value, reference) <= 1e-12, "probe vs native identity");
            probe = profile::apply_profile();
            if (repeat) {
                total.push_back(probe.seconds_total);
                gather.push_back(probe.seconds_gather_scatter);
                gemv.push_back(probe.seconds_local_gemv);
                recompute.push_back(probe.seconds_recompute);
                unassigned.push_back(probe.seconds_total - probe.seconds_gather_scatter -
                                     probe.seconds_local_gemv - probe.seconds_recompute);
            }
        }
    }
    const auto median_native = median(native);
    regular_statistics(*mesh.value, system, flags);
    std::cout << "native_forward operator=" << (packed ? "CELLPACKED" : "ASSEMBLED")
              << " allocator=ordinary DWR=unmeasured cells=" << mesh.value->cells.size()
              << " DOF=" << solution.free_dofs << " iterations=" << solution.iterations
              << " true_residual=" << solution.relative_residual
              << " wall_seconds=" << forward_seconds << " peakMiB=" << *forward_rss.value
              << " RSS_bytes_per_DOF=" << *forward_rss.value * 1048576. / solution.free_dofs
              << " wall_le_220_2=" << (forward_seconds <= 220.2)
              << " peak_lt_809=" << (*forward_rss.value < 809) << " RSS_le_3000_bytes_per_DOF="
              << (*forward_rss.value * 1048576. / solution.free_dofs <= 3000)
              << " QT=" << qoi.value->value[0] << " Qwarp=" << qoi.value->value[1]
              << " Qtrac=" << qoi.value->value[2] << std::endl;
    std::cout << "native_apply samples=" << native.size() << " median_seconds=" << median_native
              << " logical_read_bytes=" << bytes_read << " logical_write_bytes=" << bytes_written
              << " operator_stream_lower_bytes=" << stream_bytes
              << " smoother_setup_seconds=" << setup_seconds
              << " smoother_setup_measured=" << packed
              << " smoother_setup_repeated_per_apply=0 local_operator_recomputed_per_apply=0"
              << " CSR_nnz=" << system.matrix.values.size() << std::endl;
    if (packed)
        std::cout << "phase_probe equivalent_kernel=1 original_fused_partition=0 samples="
                  << total.size() << " total_median_seconds=" << median(total)
                  << " recompute_median_seconds=" << median(recompute)
                  << " gather_scatter_median_seconds=" << median(gather)
                  << " local_gemv_median_seconds=" << median(gemv)
                  << " validation_init_conversion_timers_median_seconds=" << median(unassigned)
                  << " logical_read_bytes=" << probe.bytes_read
                  << " logical_write_bytes=" << probe.bytes_written
                  << " regular=" << probe.cells_regular << " exceptional=" << probe.cells_cut
                  << std::endl;
    const auto copy = copy_bandwidth();
    std::cout << "bandwidth_model logical_bytes_per_second="
              << (bytes_read + bytes_written) / median_native
              << " logical_to_copy_ratio=" << (bytes_read + bytes_written) / median_native / copy
              << " operator_stream_lower_bytes_per_second=" << stream_bytes / median_native
              << " operator_stream_lower_to_copy_ratio=" << stream_bytes / median_native / copy
              << " DRAM_traffic=unmeasured threads=1 SharedRegular=design_only default=Assembled"
              << std::endl;
    test::require(elapsed(started) < 600, "apply benchmark exceeded ten-minute budget");
}
} // namespace
int main() {
    try {
        std::cout << std::setprecision(17);
        const auto raw = std::getenv("CHIPCAE_CUTCELL_APPLY_CASE");
        std::string kind = raw ? raw : "CHECKS";
        for (auto& c : kind)
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        test::require(kind == "CHECKS" || kind == "COMPARE" || kind == "ASSEMBLED" ||
                          kind == "CELLPACKED",
                      "unknown apply diagnostic case");
        if (kind == "CHECKS" || kind == "COMPARE")
            checks(kind == "CHECKS" ? 0 : 2);
        else
            benchmark(kind == "CELLPACKED");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
