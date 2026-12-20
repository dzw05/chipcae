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
        screen_account_check::Json report;
        report["implementation"] = screen_account_check::Json::array();
        screen_account_check::Json row;
        row["case_id"] = "parse";
        row["expected"] = "valid fixture";
        row["actual"] = "REJECT";
        row["status"] = "FAIL";
        row["diagnostic"] = "validation.parse";
        row["missing_reason"] = error.what();
        report["implementation"].push_back(row);
        report["engineering"] = screen_account_check::Json::array();
        report["eligible"] = false;
        report["retain_baseline"] = true;
        report["solver_calls"] = 0;
        std::cout << report << '\n';
        std::cerr << error.what() << '\n';
        return 1;
    }
}
