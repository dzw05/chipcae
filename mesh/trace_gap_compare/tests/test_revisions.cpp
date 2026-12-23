#include "model.hpp"

#include <iostream>
#include <optional>
#include <string_view>

int main() {
    using gap::Reference;
    using std::string_view;
    int failures = 0;
    auto check = [&](string_view name,
                     Reference before,
                     Reference after,
                     double method_before,
                     double method_after,
                     string_view reference_order,
                     string_view method_order,
                     string_view reversal) {
        const auto result = gap::compare_revisions(before, after, method_before, method_after);
        if (result.reference_order != reference_order || result.method_order != method_order ||
            result.reversal != reversal || result.conclusion != "UNVERIFIED") {
            std::cerr << name << " expected (reference, method, reversal, conclusion) = ("
                      << reference_order << ", " << method_order << ", " << reversal
                      << ", UNVERIFIED), got (" << result.reference_order << ", "
                      << result.method_order << ", " << result.reversal << ", " << result.conclusion
                      << ")\n";
            ++failures;
        }
    };

    // Order is after relative to before. No engineering tolerance was supplied.
    const Reference low{1, 1, 1}, high{3, 3, 3};
    check("same order", high, low, 5, 4, "lower", "lower", "no");
    check("reversed", low, high, 5, 4, "higher", "lower", "yes");
    check("method tie", low, high, 4, 4, "higher", "tie", "unresolved");
    check("reference tie", low, low, 4, 5, "tie", "higher", "unresolved");
    // Last refinement moves 0.25 K, larger than the 0.125 K revision change.
    check("unresolved", low, {2, 1.375, 1.125}, 5, 4, "unresolved", "lower", "unresolved");
    check("missing level", low, {std::nullopt, 3, 3}, 5, 4, "unresolved", "lower", "unresolved");
    return failures == 0 ? 0 : 1;
}
