#include "screen_account_check/check.hpp"

#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::runtime_error("expected one fixture path");
        std::ifstream input(argv[1]);
        if (!input)
            throw std::runtime_error("cannot read fixture");
        auto report = screen_account_check::check(screen_account_check::Json::parse(input));
        std::cout << report.value << '\n';
        return report.rejected ? 1 : 0;
    } catch (const std::exception& error) {
        std::cout << "{\"implementation\":[],\"engineering\":[],\"eligible\":false,"
                     "\"retain_baseline\":true,\"solver_calls\":0}\n";
        std::cerr << error.what() << '\n';
        return 1;
    }
}
