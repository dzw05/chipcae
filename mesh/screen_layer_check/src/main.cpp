#include <chipcae/mesh/screen_layer_check/check.hpp>
#include <fstream>
#include <iostream>
#include <iterator>
int main(int argc, char** argv) {
    using namespace chipcae::mesh::screen_layer_check;
    std::string id = "invalid-request";
    ResultV1 result;
    try {
        if (argc != 2)
            throw std::runtime_error("request file required");
        std::ifstream in(argv[1]);
        if (!in)
            throw std::runtime_error("request file unreadable");
        std::string bytes((std::istreambuf_iterator<char>(in)), {});
        auto request = ObjectV1::parse(bytes);
        id = request.at("case_id").as<std::string>();
        result = execute(request);
    } catch (const std::exception& e) {
        result.rejected = true;
        result.diagnostic = e.what();
        result.actual["error_object"] = e.what();
    }
    std::cout << report(id, result) << '\n';
    return result.rejected ? 2 : 0;
}
