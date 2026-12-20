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
    Session session(directory,
                    [&](std::string_view) { return current.at("rule_fixture").to_string(); });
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
            if (request.contains("rule_response_fault")) {
                result = failure("INVALID_INPUT", "/", "injected invalid rule response");
                continue;
            }
            result = session.apply(request);
        }
        std::cout << result << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        std::filesystem::remove_all(directory);
        return 2;
    }
    std::filesystem::remove_all(directory);
}
