#include <chipcae/screen_sources/v1.hpp>
#include <fstream>
#include <iostream>
using namespace chipcae::screen_sources::v1;
int main(int argc, char** argv) {
    if (argc != 3)
        return 2;
    std::ifstream input(argv[1]);
    std::string text{std::istreambuf_iterator<char>(input), {}};
    auto vectors = Object::parse(text);
    Object request = Object::null();
    for (const auto& test : vectors.array_range()) {
        for (const auto& step : test.at("steps").array_range()) {
            if (step.at("request").at("op") == "build_snapshot") {
                request = step.at("request");
                break;
            }
        }
        if (!request.is_null())
            break;
    }
    request.erase("rule_fixture");
    Object envelope;
    envelope["schema"] = "screen-power/1";
    envelope["checker_lock_sha256"] =
        "a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769";
    envelope["case"] = request.at("case");
    envelope["edit"] = Object::parse(R"({"op":"validate"})");
    auto rules = linked_power_rules();
    auto missing = envelope;
    missing.erase("schema");
    auto rejected = Object::parse(rules(missing.to_string()));
    if (rejected.at("ok").as<bool>() || rejected.at("errors")[0].at("field") != "//schema")
        return 3;
    auto accepted = Object::parse(rules(envelope.to_string()));
    std::cout << "CORRECT_ENVELOPE " << accepted << std::endl;
    if (!accepted.at("ok").as<bool>())
        return 4;
    std::filesystem::path out = argv[2];
    std::filesystem::create_directories(out);
    Session session(out, rules);
    auto result = session.apply(request);
    std::cout << "SESSION " << result << std::endl;
    if (!result.at("ok").as<bool>())
        return 5;
    std::ofstream(out / "snapshot.json") << session.snapshot_bytes();
    return 0;
}
