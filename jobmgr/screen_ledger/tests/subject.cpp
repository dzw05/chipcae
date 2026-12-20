#include "adapter.hpp"
#include "canonical.hpp"
#include "history.hpp"
#include "ledger.hpp"

#include <future>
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
                auto before = ledger->observe();
                Json event = Json::object();
                if (before.contains("attempt")) {
                    const auto attempt = before.at("attempt");
                    if (name == "drive-to-injection" && factory.controls.contains("fault") &&
                        factory.controls.at("fault").is_object()) {
                        const auto boundary = text(factory.controls.at("fault"), "boundary");
                        if (boundary == "cancellation-barrier") {
                            auto cancel = parse_strict(
                                R"({"schema":"screen/1","project_id":"P","request_id":"injected-cancel","op":"cancel","task_id":"T","attempt_id":"A1","generation":"G1"})");
                            ledger->handle(cancel.to_string());
                        }
                        if (boundary == "sealed-copy" || boundary == "result-index") {
                            factory.finish(attempt);
                            event["receipt"] = true;
                        }
                    }
                    if (name == "drive-to-injection" &&
                        factory.fault().starts_with("valid-start-")) {
                        ledger->poll(Json::object());
                        factory.finish(attempt,
                                       factory.fault() == "valid-start-kill" ||
                                           factory.fault() == "valid-start-timeout");
                        event["exited"] = true;
                        event["tree_clean"] = true;
                        event["lock_released"] = true;
                    }
                    if (name == "freeze-and-switch-generation")
                        event["generation_invalidated"] = request.at("generation");
                    if (name == "late-original-start-and-confirmation") {
                        {
                            std::ofstream signal(factory.evidence_root(attempt) /
                                                 "late-confirmation");
                            signal << "continue\n";
                        }
                        for (unsigned i = 0;
                             i < 500 && !std::filesystem::exists(factory.evidence_root(attempt) /
                                                                 "objects/confirmation.json");
                             ++i)
                            std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    }
                    if (name == "failed-exit-clean-tree" || name == "complete-and-release" ||
                        name == "verified-receipt-normal-exit-clean-tree-unlocked") {
                        factory.finish(attempt);
                        factory.tamper_artifacts(attempt);
                        event["exited"] = true;
                        event["tree_clean"] = true;
                        event["lock_released"] = true;
                    }
                    if (name == "verified-receipt-normal-exit-clean-tree-unlocked" &&
                        !factory.controls.contains("pause_before"))
                        event["receipt"] = true;
                    if (name == "release-publication" || name == "late-original-receipt")
                        event["receipt"] = true;
                }
                if (name == "drive-to-injection" && factory.fired) {
                    ledger.reset();
                    ledger =
                        std::make_unique<Ledger>(factory.root, factory.adapters(), factory.hook());
                }
                reply = ledger->poll(event);
                if (factory.fault() == "publication-lost-response" && factory.fired) {
                    ledger.reset();
                    ledger =
                        std::make_unique<Ledger>(factory.root, factory.adapters(), factory.hook());
                }
            } else if (action == "concurrent_handles") {
                reply["replies"] = Json::array();
                std::vector<std::future<Json>> calls;
                for (const auto& command : request.at("commands").array_range())
                    calls.push_back(
                        std::async(std::launch::async, [&ledger, raw = command.to_string()] {
                            return ledger->handle(raw);
                        }));
                for (auto& call : calls)
                    reply["replies"].push_back(call.get());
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
