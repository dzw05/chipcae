#include "golden.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    auto result = chipcae::mesh::screen_axes::v1::plan_mesh(
        fixture::coverage_input(), fixture::coverage_seed(), {});
    if (const auto* error = std::get_if<fixture::Error>(&result)) {
        std::cerr << "consumer expected a 24-cell plan, got " << error->code << '\n';
        return 1;
    }
    fixture::write_plan(std::get<fixture::MeshPlan>(result), argv[1]);
}
