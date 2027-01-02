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
                if (!request.contains("recover_only") && request.contains("published_previous") &&
                    request.at("published_previous").as<bool>())
                    factory.seed_previous(*ledger);
            } else if (action == "close")
                ledger.reset();
            else if (action == "handle") {
                const auto raw = factory.prepare(text(request, "raw"), *ledger);
                reply = factory.death_on_handle()
                            ? factory.writer_death([&] { return ledger->handle(raw); })
                            : ledger->handle(raw);
            } else if (action == "observe")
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
                            if (factory.death_requested() && !factory.fired)
                                factory.writer_death(
                                    [&] { return ledger->handle(cancel.to_string()); });
                            else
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
                const bool at_death_boundary =
                    name == "drive-to-injection" ||
                    (factory.fault() == "publication-lost-response" &&
                     name == "verified-receipt-normal-exit-clean-tree-unlocked");
                reply = at_death_boundary && factory.death_requested() && !factory.fired
                            ? factory.writer_death([&] { return ledger->poll(event); })
                            : ledger->poll(event);
                if (name == "constructed-material-table" && before.contains("attempt"))
                    reply = parse_strict(test::bytes(factory.evidence_root(before.at("attempt")) /
                                                     "artifacts/material-table.json"));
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
            else if (action == "install_material_evidence") {
                factory.material = Json::object();
                factory.material["layout"] = Json::null();
                factory.material["recovery"] = Json::object();
                factory.material["recovery"]["source"] = request.at("source");
            } else if (action == "remove_material_evidence")
                factory.material = Json::null();
            else if (action == "corrupted_command") {
                auto command = request.at("command");
                const auto corruption = text(request, "corruption");
                auto& input = command["case"];
                if (corruption == "empty-dies")
                    input["dies"] = Json::array();
                else if (corruption == "all-zero") {
                    for (auto& d : input["dies"].array_range()) {
                        d["power_W"] = 0;
                        for (auto& spot : d["spots"].array_range())
                            spot["power_W"] = 0;
                    }
                } else if (corruption == "negative-volume")
                    input["dies"][0]["rect_um"][2] = 0;
                else if (corruption == "duplicate-id")
                    input["dies"].push_back(input["dies"][0]);
                else if (corruption == "duplicate-logical-file") {
                    input["files"] = Json::array({Json("duplicate"), Json("duplicate")});
                } else if (corruption == "unknown-method")
                    command["method"] = "unknown/1";
                else if (corruption == "unknown-tensor") {
                    input["materials"][0]["k_W_mK"] = Json::object();
                    input["materials"][0]["k_W_mK"]["kind"] = "unknown";
                } else if (corruption == "missing-temperature-reference")
                    input["boundary"].erase("ambient_C");
                else if (corruption == "missing-preview")
                    command.erase("preview_sha256");
                else if (corruption == "missing-method")
                    command.erase("method");
                if (corruption == "unknown-error-code") {
                    try {
                        validate_error_code("foreign-error");
                    } catch (const Rejection& error) {
                        reply = reject(command, error);
                    }
                } else {
                    auto raw = command.to_string();
                    if (corruption == "NaN" || corruption == "Inf") {
                        const auto found = raw.find("0.08");
                        raw.replace(found, 4, corruption);
                    }
                    reply = ledger->handle(raw);
                }
            } else if (action == "numeric_gate")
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
