#include "checks.hpp"

#include <atomic>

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

namespace acceptance {
void record_allocation(std::size_t size) noexcept {
    if (auto limit = threshold.load(); limit && size >= limit)
        ++allocations;
}

std::vector<double> split(double low, double high, Size intervals) {
    std::vector<double> axis{low};
    axis.reserve(intervals + 1);
    for (Size i = 1; i < intervals; ++i)
        axis.push_back(low +
                       (high - low) * static_cast<double>(i) / static_cast<double>(intervals));
    axis.push_back(high);
    return axis;
}

// Checkerboard of 5,000 sources in reverse spatial order. Every background
// gap is isolated and the top layer consists of one die. The source and
// owner at each CV follow directly from its column and position in the stack.
void fragmented_sweep(Check& check) {
    auto input = coverage_input();
    input.footprint_um = {800, 800};
    input.blocks.clear();
    input.dies.resize(1);
    input.dies.front().rect_um = {0, 0, 800, 800};
    for (Id position = 9999; position >= 0; --position) {
        const Id i = position % 100, j = position / 100;
        if ((i + j) % 2 == 0) {
            const double x = 8. * i, y = 8. * j;
            input.blocks.emplace_back(10000 - position, "L1", Rect{x, y, x + 8, y + 8}, "M2");
        }
    }
    AxisSeed seed;
    seed.z_m = split(0, um(40), 50);
    auto top = split(um(40), um(80), 50);
    seed.z_m.insert(seed.z_m.end(), top.begin() + 1, top.end());
    auto p = success(check, plan_mesh(input, seed, {}));
    check(p.shape == Shape{100, 100, 100} && p.block_bounds.size() == 10001,
          "fragmented plan dimensions or merged gaps");
    check(p.regions.size() == 5002 && p.tensors.size() == 3, "fragmented source counts");
    Id visited = 0, wrong = 0;
    visit_cells(p, [&](const CellOwner& c) {
        const Id column = visited / 100;
        const bool die = visited % 100 >= 50;
        const bool patch = (column / 100 + column % 100) % 2 == 0;
        const Id expected = die ? -1 : patch ? 10000 - column : 0;
        wrong += c.cv != visited || c.block != (die ? 10000 : column) ||
                 p.block_source_id.at(c.block) != expected ||
                 c.tensor != (die     ? 2
                              : patch ? 1
                                      : 0) ||
                 c.region != p.block_region.at(c.block);
        ++visited;
    });
    check(visited == 1000000 && !wrong, "fragmented ownership at capacity");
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
                auto p = success(check, std::move(result));
                check(p.shape == shape, "capacity plan shape");
                check(success(check, checked_cells(p.shape, limits)) == static_cast<Id>(count),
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
    plan("long_axis_over_cap", {1, 1, 1000001}, 1000001, {}, false);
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
        check(success(check, checked_cells({2, 3, 4}, {})) == 24, "small checked product");
        check(success(check, checked_bytes(24, sizeof(double))) == 192, "valid byte count");
    });
    suite.run("fragmented_sweep", 1000000, fragmented_sweep);
}
} // namespace acceptance
