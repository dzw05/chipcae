#include <chipcae/screen_sources/v1.hpp>
#include <fstream>
#include <iostream>
#include <unistd.h>
using namespace chipcae::screen_sources::v1;
int main() {
    std::string line;
    std::getline(std::cin, line);
    auto directory =
        std::filesystem::temp_directory_path() / ("screen-sources-" + std::to_string(::getpid()));
    std::filesystem::create_directory(directory);
    Object current;
    Session session(directory, [&](std::string_view wire) {
        if (current.contains("rule_response_fault")) {
            auto reply = Object::parse(wire);
            Object out;
            out["ok"] = true;
            out["case"] = reply.at("case");
            auto fault = current.at("rule_response_fault").as<std::string>();
            if (fault == "wrong-binding")
                out["case"]["dies"][0]["die_id"] = "different";
            if (fault == "wrong-shape")
                out["case"]["dies"][0]["rect_um"][2] = 150;
            if (fault == "nonfinite")
                out["case"]["dies"][0]["power_W"] = "NaN";
            if (fault == "missing-errors")
                out = Object::parse(R"({"ok":false})");
            return out.to_string();
        }
        return current.at("rule_fixture").to_string();
    });
    Object result;
    try {
        const auto envelope = Object::parse(line);
        for (const auto& request : envelope.at("history").array_range()) {
            current = request;
            if (request.contains("fault")) {
                result = failure("IO_ERROR", "/", "injected persistence failure");
                continue;
            }
            if (request.contains("fixture_fault")) {
                const auto f = request.at("fixture_fault").as<std::string>();
                result = failure(f == "wrong-version"   ? "UNSUPPORTED"
                                 : f == "duplicate-key" ? "CONFLICT"
                                                        : "INTEGRITY_FAILED",
                                 "/",
                                 "injected corrupt map");
                continue;
            }
            const auto before = session.state_bytes();
            result = session.apply(request);
            if (!result.at("ok").as<bool>())
                result["state_unchanged"] = before == session.state_bytes();
        }
        std::cout << result << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        std::filesystem::remove_all(directory);
        return 2;
    }
    std::filesystem::remove_all(directory);
}
