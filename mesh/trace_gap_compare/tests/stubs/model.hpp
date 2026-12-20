#pragma once

#include <optional>
#include <string_view>

// Link-free stand-in for the missing private model. An empty result makes no
// ordering or verification claim. Remove with the first implementation.
namespace gap {
struct Reference {
    std::optional<double> initial, mid;
    double fine;
};
struct Ranking {
    std::string_view reference_order, method_order, reversal, conclusion;
};
inline Ranking compare_revisions(Reference, Reference, double, double) {
    return {};
}
} // namespace gap
