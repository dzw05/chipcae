#include "canonical.hpp"
#include "history.hpp"
#include "ledger.hpp"

#include <iostream>
#include <memory>
using namespace chipcae::screen;
int main() {
    std::unique_ptr<Ledger> ledger;
    History history;
    std::string line;
    while (std::getline(std::cin, line)) {
        Json reply = Json::object();
        try {
            const auto request = parse_strict(line);
            const auto action = text(request, "action");
            if (action == "open")
                ledger = std::make_unique<Ledger>(text(request, "root"));
            else if (action == "close")
                ledger.reset();
            else if (action == "handle")
                reply = ledger->handle(text(request, "raw"));
            else if (action == "observe")
                reply = ledger->observe();
            else if (action == "poll")
                reply = ledger->poll(request);
            else if (action == "numeric_gate")
                reply = numeric_gate(text(request, "gate"), request.at("values"));
            else if (action == "ordering") {
                const auto& f = request.at("fixture");
                reply = ordering(f.at("nx").as<std::uint64_t>(),
                                 f.at("ny").as<std::uint64_t>(),
                                 f.at("nz").as<std::uint64_t>(),
                                 request.at("case"));
            } else if (action == "canonical")
                reply = hashes(
                    text(request, "case_bytes"), request.at("snapshot"), request.at("command"));
            else if (action == "history_reopen")
                history.reopen(text(request, "path"));
            else if (action == "history_list")
                reply = history.list();
            else if (action == "history_summary")
                reply = history.summary(text(request, "native_id"));

            else
                throw std::runtime_error("private adapter control not implemented: " + action);
        } catch (const std::exception& e) {
            reply["adapter_error"] = e.what();
        }
        std::cout << reply.to_string() << '\n' << std::flush;
    }
    return std::cin.bad() ? 1 : 0;
}
