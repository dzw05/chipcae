#pragma once
#include "screen_account_check/check.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace screen_account_check {
// Leaf-private /2, with audit-data 5.2's z-contiguous CV layout. No production ABI.
struct Cell {
    std::size_t id, block;
    std::string die;
    std::array<double, 3> center;
    double volume, power, temperature;
};
struct Block {
    std::size_t id, tensor;
    std::string die;
    std::array<std::size_t, 6> bounds;
};
struct Fixture {
    static constexpr unsigned version = 2;
    Json input;
    std::array<std::vector<double>, 3> axes, conductance;
    std::array<std::size_t, 3> sizes;
    std::vector<Cell> cells;
    std::vector<Block> blocks;
    std::vector<std::array<double, 3>> tensors;
    std::vector<std::size_t> dof_cv, cv_dof;
    std::vector<double> x, rhs;
    double reference;
    std::span<const Cell> cell_view() const { return cells; }
};
struct Finding {
    std::string item;
    Json expected, actual;
    std::string status = "PASS", missing_reason;
};
struct Accounting {
    Json quantities;
    std::vector<Finding> findings;
};
Fixture parse_fixture(const Json& input);
void account(const Fixture& fixture, Accounting& result);
Report make_report(const Json& input, const Accounting& result);
Report check_arrays(const Json& input);
} // namespace screen_account_check
