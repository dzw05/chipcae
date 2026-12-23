#include "check.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>

namespace pc = chipcae::mesh::screen_patch_check::v1;
using pc::Json;
namespace {
void emit(const Json& value, const std::string& id) {
    auto start = std::chrono::steady_clock::now();
    auto report = pc::run(value, id);
    report["check_s"] =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    // Explicit max_digits10 also preserves negative zero in jsoncons.
    report.dump(std::cout,
                jsoncons::json_options().precision(std::numeric_limits<double>::max_digits10));
    std::cout << '\n';
}
void batch(Json& batch) {
    auto& base = batch.at("base");
    for (const auto& test : batch.at("cases").array_range()) {
        const auto& edits = test.at("edits");
        Json undo = Json::array();
        for (const auto& edit : edits.array_range()) {
            auto& list = base.at(pc::key(edit.at(0)));
            auto index = edit.at(1).as<std::size_t>();
            pc::require(list.is_array() && index <= list.size(), "invalid array edit");
            if (index == list.size()) {
                undo.push_back(nullptr);
                list.push_back(edit.at(2));
            } else {
                undo.push_back(list.at(index));
                if (edit.at(2).is_null()) {
                    pc::require(index + 1 == list.size(), "only tail removal supported");
                    list.resize(index);
                } else
                    list.at(index) = edit.at(2);
            }
        }
        emit(base, pc::key(test.at("case_id")));
        for (std::size_t i = edits.size(); i > 0; --i) {
            auto& edit = edits.at(i - 1);
            auto& list = base.at(pc::key(edit.at(0)));
            auto index = edit.at(1).as<std::size_t>();
            if (index == list.size())
                list.push_back(undo.at(i - 1));
            else if (undo.at(i - 1).is_null())
                list.resize(index);
            else
                list.at(index) = undo.at(i - 1);
        }
    }
}
} // namespace
int main(int argc, char** argv) {
    std::string id = argc == 2 ? argv[1] : "input";
    try {
        std::ifstream file;
        if (argc == 3) {
            file.open(argv[2]);
            if (!file)
                return 2;
        }
        std::istream& input = argc == 3 ? file : std::cin;
        std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        auto value = pc::parse(text);
        if (argc == 3 && std::string_view(argv[1]) == "--batch")
            batch(value);
        else
            emit(value, id);
    } catch (const std::exception& e) {
        std::cout << pc::invalid(id, e.what()) << '\n';
    }
    return std::cout ? 0 : 1;
}
