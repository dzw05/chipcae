#pragma once
#include "chipcae/solvers/struct_thermal/communication.hpp"
#include "chipcae/solvers/struct_thermal/thermal.hpp"
#include "operator.hpp"
#include "timing.hpp"

#include <algorithm>
#include <utility>

namespace chipcae::solvers::struct_thermal::detail {
using V = DeviceField;

// First-touch the entire allocation in parallel, including physical ghosts.
// A default-initialized host View can use a single memset for arithmetic types.
template <std::size_t N>
V zero_field(const char (&label)[N], std::size_t size) {
    V field(Kokkos::view_alloc(Kokkos::WithoutInitializing, label), size);
    Kokkos::parallel_for("zero field", size, KOKKOS_LAMBDA(int i) { field(i) = 0.; });
    return field;
}

using HostRange = Kokkos::RangePolicy<Kokkos::DefaultHostExecutionSpace>;

template <class T>
Kokkos::View<T*> upload(const std::vector<T>& host) {
    Kokkos::View<T*> result("table", host.size());
    auto staging = Kokkos::create_mirror_view(result);
    std::copy(host.begin(), host.end(), staging.data());
    Kokkos::deep_copy(result, staging);
    return result;
}

struct LocalHalo final : HaloExchange {
    Timing* timing;
    int next_level = 0;
    explicit LocalHalo(Timing* t) : timing(t) {}
    struct Copy {
        std::size_t from, to;
    };
    struct Routes final : Plan {
        Kokkos::View<Copy*> copies;
        int nz;
        Timing::LevelInfo* info = nullptr;
        void update(V field) const override {
            if (info) {
                ++info->halo_calls;
                info->halo_copy_calls += copies.extent(0) != 0;
                info->copied_columns += copies.extent(0);
            }
            if (copies.extent(0) == 0)
                return;
            const auto list = copies;
            const int height = nz + 2;
            Kokkos::parallel_for(
                "halo columns", list.extent(0), KOKKOS_LAMBDA(int n) {
                    auto pair = list(n);
                    for (int k = 0; k < height; ++k)
                        field(pair.to + k) = field(pair.from + k);
                });
        }
    };
    bool owns(int) const override { return true; }
    std::unique_ptr<Plan> bind(std::span<const Block> blocks, int nx, int ny) override {
        std::vector<Copy> routes;
        // Block order is x-major. Two binary searches locate the owner
        // without a per-cell lookup table or a linear scan over all blocks.
        const auto rowEnd =
            std::find_if(blocks.begin(), blocks.end(), [](const Block& b) { return b.x0 > 0; });
        const auto by = rowEnd - blocks.begin();
        // The coarsest levels can contain empty blocks. They still receive
        // the parent needed by their last fine cell in the negative halo.
        for (auto b : blocks) {
            auto add = [&](int i, int j) {
                if (i < 0 || i >= nx || j < 0 || j >= ny)
                    return;
                auto row = std::lower_bound(blocks.begin(),
                                            blocks.end(),
                                            i + 1,
                                            [](const Block& a, int x) { return a.x1 < x; });
                auto owner = std::lower_bound(
                    row, row + by, j + 1, [](const Block& a, int y) { return a.y1 < y; });
                routes.push_back({owner->base(i, j) - 1, b.base(i, j) - 1});
            };
            for (int i = b.x0; i < b.x1; ++i) {
                add(i, b.y0 - 1);
                add(i, b.y1);
            }
            for (int j = b.y0 - 1; j <= b.y1; ++j) {
                add(b.x0 - 1, j);
                add(b.x1, j);
            }
        }
        auto plan = std::make_unique<Routes>();
        plan->nz = blocks.front().nz;
        if (timing)
            plan->info = &timing->levels[next_level++];
        plan->copies = upload(routes);
        return plan;
    }
};

class OrderedSum final : public GlobalReduction {
    V work[2];
    Timing* timing;

public:
    explicit OrderedSum(Timing* t) : timing(t) {}
    double sum(V data) override {
        int n = data.extent_int(0);
        int ping = 0;
        int tree = 0;
        while (n > 1) {
            const int groups = (n + 63) / 64;
            auto& buffer = work[ping];
            if (buffer.extent_int(0) < groups) {
                Timer allocate(timing, "tree_allocate");
                buffer = V("ordered sums", groups);
            }
            Timer reduce(timing, "tree");
            V out = buffer;
            Kokkos::parallel_for(
                "fixed fan-in", groups, KOKKOS_LAMBDA(int i) {
                    double s = 0;
                    for (int j = i * 64; j < n && j < i * 64 + 64; ++j)
                        s += data(j);
                    out(i) = s;
                });
            data = out;
            n = groups;
            ping = 1 - ping;
            reduce.stop(tree++);
        }
        Timer read(timing, "scalar_read");
        double result = 0;
        Kokkos::deep_copy(result, Kokkos::subview(data, 0));
        return result;
    }
    void assemble(std::span<double>) override {}
};

struct Grid {
    int nx, ny, nz;
    std::size_t size = 0;
    std::vector<Block> blocks;
    std::unique_ptr<HaloExchange::Plan> halo;
    Timing* timing;
    int level;
    Grid(int x, int y, int z, int bx, int by, HaloExchange& comm, Timing* t)
        : nx(x), ny(y), nz(z), timing(t), level(0) {
        Timer build(timing, "grid", level);
        auto cut = [](int i, int n, int count) { return int(std::int64_t(i) * n / count); };
        for (int i = 0; i < bx; ++i)
            for (int j = 0; j < by; ++j) {
                const int id = i * by + j;
                if (comm.owns(id))
                    append({id,
                            cut(i, x, bx),
                            cut(i + 1, x, bx),
                            cut(j, y, by),
                            cut(j + 1, y, by),
                            z,
                            0});
            }
        bind(comm);
    }
    Grid(const Grid& fine, int sx, int sy, HaloExchange& comm)
        : nx((fine.nx + sx - 1) / sx), ny((fine.ny + sy - 1) / sy), nz(fine.nz),
          timing(fine.timing), level(fine.level + 1) {
        Timer build(timing, "grid", level);
        for (auto b : fine.blocks)
            append({b.id,
                    (b.x0 + sx - 1) / sx,
                    (b.x1 + sx - 1) / sx,
                    (b.y0 + sy - 1) / sy,
                    (b.y1 + sy - 1) / sy,
                    nz,
                    0});
        bind(comm);
    }
    void bind(HaloExchange& comm) {
        Timer routes(detailed(timing), "routes", level);
        halo = comm.bind(blocks, nx, ny);
        if (timing)
            timing->levels[level] = {nx, ny, nz, size};
    }
    void append(Block b) {
        b.offset = size;
        size += std::size_t(b.x1 - b.x0 + 2) * b.stride();
        blocks.push_back(b);
    }

    void
    collect(V a, Field& field, GlobalReduction& comm, const char* name, bool bottom = false) const {
        Timer total(timing, name);
        Timer stage(detailed(timing), "collect_mirror");
        auto host = Kokkos::create_mirror_view_and_copy(Kokkos::HostSpace(), a);
        stage.next("collect_copy");
        for (auto b : blocks)
            Kokkos::parallel_for("collect columns", HostRange(0, b.columns()), [&](int c) {
                int col = b.x(c) * ny + b.y(c);
                if (bottom)
                    field[col] = host(b.base(c) - 1);
                else
                    std::copy_n(host.data() + b.base(c), nz, field.data() + col * nz);
            });
        stage.next("collect_assemble");
        comm.assemble(field);
    }
};

// Evolution of the scheme C prototype. Store +x,+y,+z conductances once,
// placing the bottom boundary in the spare -z slot of each column.
struct Level {
    Grid grid;
    V gx, gy, gz, inv, u, b, tmp;
    explicit Level(Grid g)
        : grid(std::move(g)), gx(zero_field("gx", grid.size)), gy(zero_field("gy", grid.size)),
          gz(zero_field("gz", grid.size)), inv(zero_field("z pivots", grid.size)),
          u(zero_field("correction", grid.size)), b(zero_field("residual", grid.size)),
          tmp(zero_field("work", grid.size)) {}
    Flux flux{};
    Kokkos::View<Row*> rows;
    void build_sparse();
    void factor();
    void apply(V x, V y, bool residual = false) const;
    void sweep(int color, bool from_zero = false) const;
};

mesh::Expected<Result>
audit(const Problem&, const Options&, Result&&, Timing*, const BoundarySet* = nullptr);
bool pcg(const Problem&,
         const Options&,
         Level&,
         V rhs,
         V solution,
         Result&,
         HaloExchange&,
         GlobalReduction&);
} // namespace chipcae::solvers::struct_thermal::detail
