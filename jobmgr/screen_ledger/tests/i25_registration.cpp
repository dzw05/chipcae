#include "adapter.hpp"

#include <iostream>
using namespace chipcae::screen;
namespace {
void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
Json business(const Json& state) {
    Json out = Json::object();
    for (const auto* key :
         {"accounts", "designs", "attempt_no", "dispatches", "debit_transactions"})
        out[key] = state.at(key);
    return out;
}
} // namespace
int main(int argc, char** argv) try {
    if (argc != 2)
        return 2;
    const std::string mode = argv[1];
    const std::string tag = "prevalidation-only-not-publishable";
    const auto root = std::filesystem::temp_directory_path() /
                      ("i25-" + tag + "-" + chipcae::jobmgr::make_run_id());
    test::Factory factory;
    factory.root = root;
    factory.controls["signed_fixture"] = "independent-test-double";
    auto adapters = factory.adapters();
    unsigned launches = 0;
    const auto launch = adapters.launch;
    adapters.launch = [&](const Json& a) {
        ++launches;
        return launch(a);
    };
    auto ledger = std::make_unique<Ledger>(root, adapters);
    auto command = [&](const std::string& id) {
        auto c = factory.vectors.at("submit_without_case");
        c["project_id"] = tag + "-project";
        c["task_id"] = tag + "-original-task";
        c["design_id"] = tag + "-design-" + id;
        c["request_id"] = tag + "-submit-" + id;
        c["budget"]["total_heat_cells"] = 48;
        c["case"] =
            parse_strict(test::bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json"));
        if (id == "B") {
            c["design_parent_id"] = tag + "-design-A";
            c["case"]["dies"][0]["power_W"] = 0.09;
            const auto identity = input_identity(c.at("case"));
            c["input_hash"] = identity.at("input_hash");
            c["physics_hash"] = identity.at("physics_hash");
        }
        factory.current_case = c.at("case");
        auto p = c;
        p["op"] = "preview";
        p["request_id"] = tag + "-preview-" + id;
        p.erase("preview_sha256");
        const auto before = business(ledger->observe());
        const auto reply = ledger->handle(p.to_string());
        require(reply.contains("preview_sha256"), reply.to_string());
        require(business(ledger->observe()) == before, "preview registered business state");
        c["preview_sha256"] = reply.at("preview_sha256");
        return c;
    };
    auto first = command("A");
    if (mode == "wrong_preview" || mode == "rejected") {
        const auto before = business(ledger->observe());
        if (mode == "wrong_preview")
            first["preview_sha256"] = std::string(64, '0');
        else
            first["budget"]["heat_solves"] = 0;
        const auto reply = ledger->handle(first.to_string());
        require(text(reply, "status") != "accepted", reply.to_string());
        require(reply.to_string().find(mode == "wrong_preview"
                                           ? "INTEGRITY_FAILED"
                                           : "BUDGET_EXCEEDED") != std::string::npos,
                reply.to_string());
        require(business(ledger->observe()) == before && launches == 0,
                "rejection changed registration");
    } else {
        const auto reply = ledger->handle(first.to_string());
        require(text(reply, "status") == "accepted" && launches == 1, reply.to_string());
        const auto accepted = business(ledger->observe());
        if (mode == "replay") {
            require(ledger->handle(first.to_string()) == reply, "replay changed reply");
            require(business(ledger->observe()) == accepted && launches == 1,
                    "replay charged/launched");
        } else if (mode == "intent") {
            first["purpose"] = "changed-intent";
            const auto conflict = ledger->handle(first.to_string());
            require(conflict.to_string().find("REQUEST_CONFLICT") != std::string::npos,
                    conflict.to_string());
            require(business(ledger->observe()) == accepted && launches == 1,
                    "conflict changed business");
        } else {
            ledger->poll(Json::object());
            factory.finish(ledger->observe().at("attempt"));
            Json event = Json::object();
            event["receipt"] = true;
            const auto result = ledger->poll(event);
            require(result.contains("result_id"), result.to_string());
            auto second = command("B");
            const auto second_reply = ledger->handle(second.to_string());
            require(text(second_reply, "status") == "accepted" && launches == 2,
                    second_reply.to_string());
            auto state = ledger->observe();
            require(state.at("accounts").size() == 1 && state.at("designs").size() == 2,
                    "task account split");
            const auto& account = state.at("accounts").object_range().begin()->value();
            require(account.at("versions").as<unsigned>() == 2, "versions did not accumulate");
            require(account.at("cells").as<unsigned>() ==
                        2 * state.at("reserved_cells").as<unsigned>(),
                    "cells did not accumulate");
            if (mode == "reopen") {
                const auto before = business(state);
                ledger.reset();
                ledger = std::make_unique<Ledger>(root, adapters);
                require(business(ledger->observe()) == before && launches == 2,
                        "reopen charged/launched");
                ledger->handle(second.to_string());
                require(business(ledger->observe()) == before && launches == 2,
                        "reopened replay charged/launched");
            }
            factory.finish(ledger->observe().at("attempt"));
            ledger->poll(event);
            if (mode == "cumulative") {
                auto third = command("C");
                const auto before = business(ledger->observe());
                const auto denied = ledger->handle(third.to_string());
                require(denied.to_string().find("BUDGET_EXCEEDED") != std::string::npos,
                        denied.to_string());
                require(business(ledger->observe()) == before && launches == 2,
                        "third version bypassed cumulative ceiling");
            }
        }
    }
    ledger.reset();
    std::cout << mode << " PASS store=" << root << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
