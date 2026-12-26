#pragma once
#include "chipcae/solvers/struct_thermal/thermal.hpp"
#include "native_boundary.hpp"

#include <chrono>
#include <limits>

namespace chipcae::solvers::struct_thermal::detail {

// One recorder per benchmark invocation. Only the host dispatch thread writes it.
struct Timing {
    struct LevelInfo {
        int nx = 0, ny = 0, nz = 0;
        std::size_t slots = 0, halo_calls = 0, halo_copy_calls = 0, copied_columns = 0;
    };
    struct Sample {
        const char* stage;
        int level, step, tree;
        double seconds;
    };
    bool fine = false;
    int step = 0, checks = 0, restarts = 0;
    // As in hierarchy(), each step removes at least one index bit.
    std::array<LevelInfo, 2 * std::numeric_limits<int>::digits + 1> levels{};
    std::vector<Sample> samples;
};

inline Timing* detailed(Timing* t) {
    return t && t->fine ? t : nullptr;
}

// Adjacent stages share a timestamp. No clock reads when disabled, no device fences.
class Timer {
    using Clock = std::chrono::steady_clock;
    Timing* timing;
    const char* name;
    int level;
    Clock::time_point start;
    Clock::duration elapsed{};

public:
    Timer(Timing* t, const char* stage, int index = -1) : timing(t), name(stage), level(index) {
        resume();
    }
    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;
    ~Timer() { stop(); }

    void pause() {
        if (timing)
            elapsed += Clock::now() - start;
    }
    void resume() {
        if (timing)
            start = Clock::now();
    }
    void next(const char* stage, int tree = -1) {
        if (!timing)
            return;
        auto end = Clock::now();
        auto seconds = std::chrono::duration<double>(elapsed + (end - start)).count();
        timing->samples.push_back({name, level, timing->step, tree, seconds});
        start = end;
        elapsed = {};
        name = stage;
    }
    void finish_as(const char* stage) {
        name = stage;
        stop();
    }
    void stop(int tree = -1) {
        next(nullptr, tree);
        timing = nullptr;
    }
};

mesh::Expected<Result>
solve_impl(const Problem&, const Options&, Timing*, const BoundarySet* = nullptr);
} // namespace chipcae::solvers::struct_thermal::detail
