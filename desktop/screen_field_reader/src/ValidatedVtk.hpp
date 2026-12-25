#pragma once

#include "screen_field_reader/v1/ResultSessionAdapter.hpp"

namespace screen_field_reader::v1::detail {
// Internal two-stage adapter: neither stage retains a reference to caller-owned evidence.
class ValidatedVtk {
public:
    explicit ValidatedVtk(const PublishedResultContext& context);
    VtkResult load() const;

private:
    const PublishedResultContext frozen_;
    const OpenResult validated_;
};
} // namespace screen_field_reader::v1::detail
