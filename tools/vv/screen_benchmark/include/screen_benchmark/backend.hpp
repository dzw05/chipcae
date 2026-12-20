// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "screen_benchmark/types.hpp"

#include <string_view>

namespace screen_benchmark::v1 {
class Backend {
public:
    virtual ~Backend() = default;
    virtual std::string_view capabilities() const = 0;
    virtual Context prepare(const Case&, const Selection&) = 0;
    // Contiguous, borrowed input and output arrays; no JSON array exchange.
    virtual void execute(Context&, std::span<const double> rhs, std::span<double> field) = 0;
    virtual Evidence collect_evidence() const = 0;
};
} // namespace screen_benchmark::v1
