#pragma once

#include <Kokkos_Core.hpp>
#include <memory>
#include <span>

namespace chipcae::solvers::struct_thermal {
using DeviceField = Kokkos::View<double*>;

// Half-open global ranges. Local storage includes a ghost on both sides
// of each dimension. The z ghosts are physical boundaries on every level.
struct Block {
    int id, x0, x1, y0, y1, nz;
    std::size_t offset;
    KOKKOS_INLINE_FUNCTION int columns() const { return (x1 - x0) * (y1 - y0); }
    KOKKOS_INLINE_FUNCTION int x(int col) const { return x0 + col / (y1 - y0); }
    KOKKOS_INLINE_FUNCTION int y(int col) const { return y0 + col % (y1 - y0); }
    KOKKOS_INLINE_FUNCTION int stride() const { return (y1 - y0 + 2) * (nz + 2); }
    KOKKOS_INLINE_FUNCTION std::size_t base(int i, int j) const {
        return offset + std::size_t(i - x0 + 1) * stride() + (j - y0 + 1) * (nz + 2) + 1;
    }
    KOKKOS_INLINE_FUNCTION std::size_t base(int col) const { return base(x(col), y(col)); }
};

class HaloExchange {
public:
    struct Plan {
        virtual ~Plan() = default;
        // Fill one layer including corners before the next default-space kernel.
        virtual void update(DeviceField) const = 0;
    };
    virtual ~HaloExchange() = default;
    // Ownership by block id must remain fixed down the hierarchy.
    virtual bool owns(int id) const = 0;
    virtual std::unique_ptr<Plan> bind(std::span<const Block> local, int nx, int ny) = 0;
};

class GlobalReduction {
public:
    virtual ~GlobalReduction() = default;
    // Entries are global xy columns or a single local count. Absent columns contribute
    // zero. Use a fixed summation tree, independent of execution order.
    virtual double sum(DeviceField columns) = 0;
    // Host audit fields are indexed by global DOF with disjoint owners.
    virtual void assemble(std::span<double> field) = 0;
};
} // namespace chipcae::solvers::struct_thermal
