#include "checks.hpp"

#include <atomic>
#include <cstdlib>
#include <new>

namespace {
// Observe real vector allocations, including temporary arrays discarded before
// return. Count only cell-sized requests so axis scratch and diagnostics fit.
std::atomic<std::size_t> threshold{0}, allocations{0};
struct Probe {
    explicit Probe(std::size_t bytes) {
        allocations = 0;
        threshold = bytes;
    }
    ~Probe() { threshold = 0; }
};
} // namespace

void* operator new(std::size_t size) {
    if (auto limit = threshold.load(); limit && size >= limit)
        ++allocations;
    if (auto* p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete(void* ptr) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}
void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

namespace acceptance {
std::vector<double> split(double low, double high, Size intervals) {
    std::vector<double> axis{low};
    for (Size i = 1; i < intervals; ++i)
        axis.push_back(low +
                       (high - low) * static_cast<double>(i) / static_cast<double>(intervals));
    axis.push_back(high);
    return axis;
}

void capacity_tests(Suite& suite) {
    suite.run("allocation_control", 1, [](Check& check) {
        {
            Probe probe(1024);
            std::vector<double> buffer(1024);
            buffer.at(0) = 1;
        }
        check(allocations > 0, "allocation probe inactive");
    });

    auto plan = [&](const std::string& name, Shape shape, Size count, Limits limits, bool allowed) {
        suite.run(name, count, [&](Check& check) {
            // One full-width die. Deliberately omit the layer break from the
            // seed, so applying limits to the unaugmented axes would be wrong.
            auto input = coverage_input();
            input.blocks.clear();
            input.dies.resize(1);
            input.dies[0].rect_um = {0, 0, 320, 240};
            auto [nx, ny, nz] = shape;
            AxisSeed seed{split(0, um(320), nx), split(0, um(240), ny), split(0, um(40), nz / 2)};
            seed.z_m.pop_back();
            auto top = split(um(40), um(80), nz - nz / 2);
            seed.z_m.insert(seed.z_m.end(), top.begin() + 1, top.end());
            auto result = [&] {
                Probe probe(count);
                return plan_mesh(input, seed, limits);
            }();
            if (allowed) {
                auto p = success(std::move(result));
                check(p.shape == shape, "capacity plan shape");
                check(success(checked_cells(p.shape, limits)) == static_cast<Id>(count),
                      "capacity count");
            } else {
                check(allocations == 0, "allocated cell storage before limit rejection");
                rejected(check, result, "BUDGET_EXCEEDED");
            }
        });
    };
    plan("below_cap", {99, 111, 91}, 999999, {}, true);
    plan("at_cap", {100, 100, 100}, 1000000, {}, true);
    plan("above_cap", {1, 101, 9901}, 1000001, {2500000, 2500000}, false);
    plan("reservation", {100, 100, 100}, 1000000, {999999, 1000000}, false);
    plan("budget", {100, 100, 100}, 1000000, {1000000, 999999}, false);

    auto invalid = [&](const std::string& name, auto count) {
        suite.run(name, 1, [&](Check& check) {
            auto result = [&] {
                Probe probe(1024);
                return count();
            }();
            check(allocations == 0, "unexpected buffer during count-only preflight");
            rejected(check, result, "INPUT_INVALID");
        });
    };
    invalid("zero_x", [] { return checked_cells({0, 3, 4}, {}); });
    invalid("zero_y", [] { return checked_cells({2, 0, 4}, {}); });
    invalid("zero_z", [] { return checked_cells({2, 3, 0}, {}); });
    invalid("xy_overflow", [] { return checked_cells({1ULL << 32, 1ULL << 32, 1}, {}); });
    invalid("xyz_overflow", [] { return checked_cells({1ULL << 31, 2, 1ULL << 32}, {}); });
    invalid("id_narrowing", [] { return checked_cells({1ULL << 62, 2, 1}, {}); });
    invalid("byte_overflow", [] { return checked_bytes((1ULL << 61) + 1, sizeof(double)); });
    suite.run("valid_counts", 24, [](Check& check) {
        check(success(checked_cells({2, 3, 4}, {})) == 24, "small checked product");
        check(success(checked_bytes(24, sizeof(double))) == 192, "valid byte count");
    });
}
} // namespace acceptance
