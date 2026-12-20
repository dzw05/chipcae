#include <nlohmann/json.hpp>

// TEST-FIRST ONLY. Replace this test seam with calls to the leaf codec when it exists.
// Empty output intentionally satisfies neither success nor protocol-rejection assertions.
// No production target, header, error code, or existing behavior is introduced here.
nlohmann::json receipt_under_test(const nlohmann::json&) {
    return nlohmann::json::object();
}
