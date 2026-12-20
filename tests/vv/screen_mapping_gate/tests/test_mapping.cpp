// SPDX-License-Identifier: Apache-2.0
#include "generate.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <vector>

namespace {
using namespace screen_mapping_gate;
using namespace mapping_fixtures;
void require(bool condition, const std::string& reason) {
    if (!condition)
        throw std::runtime_error(reason);
}
void check_vector(const Vector& v) {
    const auto report = check_mapping(v.layout, v.observation);
    std::string failures;
    for (const auto& e : v.expected) {
        std::vector<const Check*> found;
        for (const auto& c : report.checks)
            if (c.check_id == e.check_id && c.object_id == e.object_id)
                found.push_back(&c);
        const auto key = e.check_id + "/" + e.object_id;
        if (found.size() != 1) {
            failures +=
                " [" + key + ": expected one verdict, got " + std::to_string(found.size()) + "]";
            continue;
        }
        const auto& c = *found[0];
        if (c.status != e.status)
            failures += " [" + key + ": wrong status]";
        if (c.check_id == "connection" && c.status == Status::pass &&
            (!std::isfinite(c.value) || std::abs(c.value - 1) > 1e-12))
            failures += " [" + key + ": connection value must be a dimensionless area ratio]";
        if (c.unit != e.unit)
            failures += " [" + key + ": wrong unit]";
        if (e.reason_required && c.reason.empty())
            failures += " [" + key + ": missing reason]";
        if (c.status == Status::unverified && c.reason.empty())
            failures += " [" + key + ": evidence gap has no reason]";
    }
    require(failures.empty(), failures);
}
bool complete(const std::set<std::string>& required,
              const std::vector<std::string>& executed,
              std::size_t skipped) {
    const std::set<std::string> actual(executed.begin(), executed.end());
    return !required.empty() && !executed.empty() && skipped == 0 &&
           actual.size() == executed.size() && actual == required;
}
struct Runner {
    std::set<std::string> required;
    std::vector<std::string> executed;
    std::ofstream metrics;
    std::size_t failed{}, exchange_bytes{};
    explicit Runner(const char* path) : metrics(path) {
        require(metrics.good(), "cannot open metrics output");
        metrics << "case\tstage_wall_s\tinput_cells\tpeak_rss_bytes\texchange_bytes\tstatus\n";
    }
    void run(const std::string& name, std::size_t cells, const std::function<void()>& fn) {
        require(required.contains(name), "unexpected case " + name);
        executed.push_back(name);
        exchange_bytes = 0;
        const auto start = std::chrono::steady_clock::now();
        bool ok = true;
        try {
            fn();
        } catch (const std::exception& e) {
            ok = false;
            ++failed;
            std::cout << "FAIL " << name << ": " << e.what() << '\n';
        }
        struct rusage usage{};
        require(getrusage(RUSAGE_SELF, &usage) == 0, "whole-process RSS unavailable");
        // Linux ru_maxrss is KiB. The gate uses decimal GB, 1,000,000,000 bytes.
        const auto rss = static_cast<std::uint64_t>(usage.ru_maxrss) * 1024;
        if (rss > 1'000'000'000) {
            ok = false;
            ++failed;
            std::cout << "FAIL " << name << ": whole-process RSS exceeds 1 GB\n";
        }
        const auto seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        metrics << name << '\t' << seconds << '\t' << cells << '\t' << rss << '\t' << exchange_bytes
                << '\t' << (ok ? "PASS" : "FAIL") << '\n';
        metrics.flush();
        require(metrics.good(), "metrics write failed");
    }
};
void indexing() {
    std::string failures;
    std::size_t literal = 0;
    for (std::size_t j = 0; j < 3; ++j)
        for (std::size_t i = 0; i < 2; ++i)
            for (std::size_t k = 0; k < 4; ++k, ++literal)
                if (cell_index(i, j, k, 2, 3, 4) != literal)
                    failures += " index/" + std::to_string(literal);
    require(failures.empty(), "2x3x4 expected ((j*nx+i)*nz+k); mismatches:" + failures);
}
Vector nonsquare(const std::string& name) {
    auto v = half(name);
    v.layout.dimensions = {2, 3, 4};
    v.layout.x = {0, 1, 3};
    v.layout.y = {0, 4, 12, 24};
    v.layout.z = {0, 1, 4, 11, 26};
    v.layout.layers = {{"L0", 0, 26}};
    v.layout.copper = {rectangle("full", "L0", 0, 0, 3, 24)};
    // Explicit analytic widths (1,2)*(4,8,12)*(1,3,7,15), j,i,k order.
    const std::vector<double> volumes = {4,  12, 28,  60,  8,  24, 56, 120, 8,  24, 56,  120,
                                         16, 48, 112, 240, 12, 36, 84, 180, 24, 72, 168, 360};
    v.observation.cells.clear();
    v.expected.clear();
    for (std::size_t i = 0; i < volumes.size(); ++i) {
        v.observation.cells.push_back({volumes[i], {0, 1}, {4, 4, 4}});
        v.expected.push_back({"cell_volume", "cell/" + std::to_string(i), Status::pass, "m^3"});
    }
    v.observation.layer_copper_volumes = {1872};
    v.expected.push_back({"layer_volume", "L0", Status::pass, "m^3"});
    return v;
}
std::size_t serialization() {
    const std::vector<std::uint64_t> bits = {0,
                                             0x8000000000000000ULL,
                                             1,
                                             0x3ff0000000000001ULL,
                                             0x3ff0000000000000ULL,
                                             0x7fefffffffffffffULL,
                                             0x7ff8000000001234ULL};
    Report input;
    for (std::size_t i = 0; i < bits.size(); ++i)
        input.checks.push_back({"auxiliary",
                                std::to_string(i),
                                Status::pass,
                                std::bit_cast<double>(bits[i]),
                                "1",
                                "synthetic"});
    const auto bytes = serialize_report(input);
    require(!bytes.empty(), "serializer produced no exchange record");
    require(bytes == serialize_report(input), "serialization is not deterministic");
    const auto copy = deserialize_report(bytes);
    require(copy.checks.size() == bits.size(), "round trip lost objects");
    for (std::size_t i = 0; i < bits.size(); ++i) {
        require(std::bit_cast<std::uint64_t>(copy.checks[i].value) == bits[i],
                "f8 bit pattern lost at " + std::to_string(i));
        require(copy.checks[i].object_id == input.checks[i].object_id, "identifier changed");
    }
    return bytes.size();
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "output path required\n";
        return 2;
    }
    try {
        Runner runner(argv[1]);
        // Independent manifest: removing a generated vector cannot shrink required coverage.
        runner.required = {"shared_edge_bridge",
                           "crossing_diagonals_union",
                           "unsupported_slope_evidence",
                           "serialization_rejects_malformed",
                           "half_copper",
                           "full_copper",
                           "zero_copper",
                           "zero_power_empty_source_keeps_geometry",
                           "overlap_union",
                           "explicit_hole",
                           "boundary_clipping",
                           "plus45",
                           "minus45",
                           "partial_cell_nonuniform_layers",
                           "wiener_lower_inclusive",
                           "wiener_upper_inclusive",
                           "scalar_tensor",
                           "case_sensitive_ids",
                           "connected_strip",
                           "volume_above_gate",
                           "volume_below_gate",
                           "zero_requires_exact_zero",
                           "negative_eigenvalue",
                           "zero_eigenvalue",
                           "nan_tensor",
                           "infinite_tensor",
                           "copper_fraction_as_conductivity",
                           "wiener_step_below",
                           "wiener_step_above",
                           "wrong_fraction_inside_wiener",
                           "fraction_out_of_range",
                           "fraction_partition",
                           "fraction_nan",
                           "unsupported_tensor",
                           "wrong_tensor_enum_case",
                           "duplicate_polygon_id",
                           "duplicate_layer_id",
                           "duplicate_material_id",
                           "missing_layer",
                           "missing_material",
                           "unresolved_layer",
                           "missing_reference",
                           "invalid_dimensions",
                           "product_overflow",
                           "invalid_layer_thickness",
                           "negative_volume",
                           "nan_volume",
                           "infinite_volume",
                           "missing_cells",
                           "missing_required_geometry",
                           "unknown_connectivity",
                           "vendor_without_original",
                           "known_failure_precedes_missing_evidence",
                           "slit_false_bridge",
                           "island_false_bridge",
                           "cell_errors_do_not_cancel",
                           "layer_errors_do_not_cancel",
                           "blind_via",
                           "buried_via",
                           "false_through_span",
                           "reversed_endpoints",
                           "missing_contact",
                           "duplicate_contribution",
                           "duplicate_via_identity",
                           "conflicting_via_identity",
                           "threshold_positive_low",
                           "threshold_positive_equal",
                           "threshold_positive_high",
                           "threshold_negative_low",
                           "threshold_negative_equal",
                           "threshold_negative_high",
                           "end_to_end_positive_low",
                           "end_to_end_positive_high",
                           "end_to_end_negative_low",
                           "end_to_end_negative_high",
                           "non_square_index",
                           "non_square_volume",
                           "prototype_permutation",
                           "morton_permutation",
                           "serialization_f8",
                           "display_rounding_decision",
                           "aggregate_guards",
                           "million_cells_resource",
                           "analytic_annulus",
                           "clipped_circle_missing_evidence",
                           "missing_connection",
                           "rational_overflow",
                           "invalid_axis",
                           "invalid_scale",
                           "unknown_layout_schema",
                           "unknown_observation_schema"};
        runner.required.insert("foldback_connectivity");
        runner.run("foldback_connectivity", 1, [] {
            for (bool rotated : {false, true}) {
                for (bool broken : {false, true}) {
                    LayoutV1 l;
                    l.x = {0, 6};
                    l.y = {0, 5};
                    auto strip = [&](std::string id, int a, int b, int c, int d) {
                        l.copper.push_back({id, "L0", {{a, b}, {c, b}, {c, d}, {a, d}}, {}});
                    };
                    strip("A", 0, 0, 5, 1);
                    strip("B", 4, 1, 5, 2);
                    strip("C", 1, 2, 5, 3);
                    strip("D", 1, 3, 2, 4);
                    strip("E", broken ? 2 : 1, 4, 6, 5);
                    if (rotated) {
                        std::swap(l.x, l.y);
                        for (auto& p : l.copper)
                            for (auto& q : p.outer)
                                std::swap(q.x, q.y);
                    }
                    MappingObservationV1 o;
                    const double volume = broken ? 15 : 16;
                    o.cells = {{volume, {1 - volume / 30, volume / 30}, {2, 2, 2}}};
                    o.layer_copper_volumes = {volume};
                    for (bool claim : {false, true}) {
                        o.bridges = {{"bridge", "L0", rotated ? "y" : "x", claim}};
                        bool found = false;
                        for (const auto& c : check_mapping(l, o).checks)
                            if (c.check_id == "connectivity") {
                                found = true;
                                require(c.status == (claim != broken ? Status::pass : Status::fail),
                                        "foldback connectivity disagrees with positive-width path");
                            }
                        require(found, "missing connectivity verdict");
                    }
                }
            }
        });
        for (const auto& v : positive_vectors())
            runner.run(v.name, v.observation.cells.size(), [&] { check_vector(v); });
        for (const auto& v : mutations())
            runner.run(v.name, v.observation.cells.size(), [&] { check_vector(v); });
        const double threshold = 1e-12;
        for (int sign : {1, -1}) {
            const std::string prefix = sign > 0 ? "threshold_positive_" : "threshold_negative_";
            const std::array<double, 3> values = {
                std::nextafter(threshold, 0.0),
                threshold,
                std::nextafter(threshold, std::numeric_limits<double>::infinity())};
            const std::array<std::string, 3> suffix = {"low", "equal", "high"};
            for (std::size_t i = 0; i < 3; ++i)
                runner.run(prefix + suffix[i], 0, [&, i] {
                    require(check_relative_error(sign * values[i]) ==
                                (i == 2 ? Status::fail : Status::pass),
                            "inclusive abs(relative_error) <= 1e-12 verdict missing or incorrect");
                });
            for (bool high : {false, true}) {
                const auto name = std::string("end_to_end_") +
                                  (sign > 0 ? "positive_" : "negative_") + (high ? "high" : "low");
                runner.run(name, 1, [&] {
                    auto v = half(name);
                    const double edge = 8 * (1 + sign * threshold);
                    v.observation.cells[0].copper_volume =
                        high ? (sign > 0 ? edge : std::nextafter(edge, 0.0))
                             : std::nextafter(edge, 8.0);
                    v.expected = {
                        {"cell_volume", "cell/0", high ? Status::fail : Status::pass, "m^3", high}};
                    check_vector(v);
                });
            }
        }
        runner.run("non_square_index", 24, indexing);
        for (const auto& name :
             {"non_square_volume", "prototype_permutation", "morton_permutation"})
            runner.run(name, 24, [&] {
                auto v = nonsquare(name);
                if (v.name != "non_square_volume") {
                    // Explicit incompatible orderings; all entries are retained and layer sum is
                    // unchanged.
                    if (v.name == "prototype_permutation")
                        std::swap(v.observation.cells[1], v.observation.cells[4]);
                    else
                        std::swap(v.observation.cells[2], v.observation.cells[8]);
                    for (auto& e : v.expected)
                        if (e.object_id ==
                                (v.name == "prototype_permutation" ? "cell/1" : "cell/2") ||
                            e.object_id ==
                                (v.name == "prototype_permutation" ? "cell/4" : "cell/8")) {
                            e.status = Status::fail;
                            e.reason_required = true;
                        }
                }
                check_vector(v);
            });
        runner.run("serialization_f8", 0, [&] { runner.exchange_bytes = serialization(); });
        runner.run("serialization_rejects_malformed", 0, [&] {
            Report input{{{"test", "object", Status::pass, 1, "1", ""}}};
            const auto valid = serialize_report(input);
            std::vector<std::string> broken = {
                "", "SMGR/2", valid.substr(0, valid.size() - 1), valid + "x"};
            auto bad_count = valid;
            bad_count[6] = static_cast<char>(255);
            broken.push_back(bad_count);
            for (const auto& bytes : broken) {
                bool rejected = false;
                try {
                    (void)deserialize_report(bytes);
                } catch (const std::invalid_argument&) {
                    rejected = true;
                }
                runner.exchange_bytes += bytes.size();
                require(rejected, "malformed exchange accepted");
            }
        });
        runner.run("display_rounding_decision", 0, [&] {
            const auto high = std::nextafter(threshold, std::numeric_limits<double>::infinity());
            Report input{{{"volume_relative", "cell/0", Status::fail, high, "1", "above gate"}}};
            const auto bytes = serialize_report(input);
            runner.exchange_bytes = bytes.size();
            const auto copy = deserialize_report(bytes);
            require(copy.checks.size() == 1, "decision lost in serialization");
            require(copy.checks[0].status == Status::fail &&
                        check_relative_error(copy.checks[0].value) == Status::fail,
                    "display precision changed verdict");
        });
        runner.run("aggregate_guards", 0, [] {
            require(!complete({}, {}, 0), "empty suite accepted");
            require(!complete({"a", "b"}, {"a"}, 0), "missing required case accepted");
            require(!complete({"a"}, {"a"}, 1), "unexpected skip accepted");
            require(!complete({"a"}, {"a", "a"}, 0), "duplicate execution accepted");
            require(complete({"a", "b"}, {"b", "a"}, 0), "complete suite rejected");
        });
        runner.run("million_cells_resource", 1'000'000, [] {
            const auto v = million_cells();
            const auto report = check_mapping(v.layout, v.observation);
            require(std::count_if(report.checks.begin(),
                                  report.checks.end(),
                                  [](const auto& c) {
                                      return c.check_id == "cell_volume" &&
                                             c.status == Status::pass;
                                  }) == 1'000'000,
                    "1M cell verdicts must execute, not a reduced resource surrogate");
            check_vector(v);
        });
        require(complete(runner.required, runner.executed, 0), "required-case registry mismatch");
        std::cout << "executed=" << runner.executed.size() << " required=" << runner.required.size()
                  << " failed=" << runner.failed << " skipped=0\n";
        return runner.failed == 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "aggregate failure: " << e.what() << '\n';
        return 1;
    }
}
