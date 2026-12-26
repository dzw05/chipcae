#include "screen_adapters.hpp"
#include "native.hpp"

namespace chipcae::screen {
Adapters production_adapters() {
    Adapters adapters;
    adapters.capability = [](const Json& command) -> Json {
        // Native preparation currently declares dispatchable=false and has no
        // independently verified dual signatures. Do not promote it to a lock.
        const auto native = parse_strict(native_v1::capabilities());
        throw Rejection("UNSUPPORTED", "envelope", text(command, "request_id"),
                        "/method", "native preparation is not dispatchable: " + native.to_string());
    };
    adapters.source = [](const Json&) -> Json {
        throw Rejection("UNSUPPORTED", "file", "source", "/source_hash",
                        "trusted upstream original lookup unavailable");
    };
    // Validator, planner, preview authority and result/exit observers are absent.
    // Ledger's existing missing-adapter gates reject rather than trust wire data.
    return adapters;
}
}
