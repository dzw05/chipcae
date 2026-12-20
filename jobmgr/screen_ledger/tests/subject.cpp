#include "adapter.hpp"
#include "canonical.hpp"
#include "history.hpp"
#include "ledger.hpp"

#include <iostream>
#include <memory>
using namespace chipcae::screen;
int main() {
    std::unique_ptr<Ledger> ledger;
    History history;
    test::Factory factory;
    std::string line;
    while (std::getline(std::cin, line)) {
        Json reply = Json::object();
        try {
            const auto request = parse_strict(line);
            const auto action = text(request, "action");
            if (action == "open") {
                if (!request.contains("recover_only"))
                    factory.controls = request;
                factory.root = text(request, "root");
                ledger = std::make_unique<Ledger>(factory.root, factory.adapters(), factory.hook());
            } else if (action == "close")
                ledger.reset();
            else if (action == "handle")
                reply = ledger->handle(text(request, "raw"));
            else if (action == "observe")
                reply = ledger->observe();
            else if (action == "poll") {
                const auto name = text(request, "evidence");
                const auto before = ledger->observe();
                Json event = Json::object();
                if (before.contains("attempt") &&
                    (name == "failed-exit-clean-tree" || name == "complete-and-release")) {
                    factory.finish(before.at("attempt"));
                    event["exited"] = true;
                    event["tree_clean"] = true;
                    event["lock_released"] = true;
                }
                if (name == "drive-to-injection" && factory.fired) {
                    ledger.reset();
                    ledger =
                        std::make_unique<Ledger>(factory.root, factory.adapters(), factory.hook());
                }
                reply = ledger->poll(event);
            } else if (action == "concurrent_handles") {
                reply["replies"] = Json::array();
                for (const auto& command : request.at("commands").array_range())
                    reply["replies"].push_back(ledger->handle(command.to_string()));
            } else if (action == "set_selection")
                factory.pc = text(request, "selection_pc");
            else if (action == "replace_trusted_lock_fixture")
                factory.lock_corruption = text(request, "corruption");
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
