#include <chipcae/mesh/screen_layer_check/check.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace chipcae::mesh::screen_layer_check;
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("structured recovery assertion");
}
int main() {
    try {
        {
            std::vector<double> axis{0, 1, 2}, unit{0, 1};
            std::vector<std::size_t> mapping{0, 1};
            std::vector<double> temperatures{304, 312}, zeros(2), internal{2, 0};
            std::vector<BlockV1> materials{{-1, 0, 0, {0, 0, 0}, {1, 1, 1}},
                                           {-1, 1, 1, {1, 0, 0}, {2, 1, 1}}};
            std::vector<std::array<double, 3>> conductivities{{1e18, 1, 1}, {1, 1, 1}};
            std::vector<BoundaryV1> adiabatic(10, {"adiabatic", 300, 0, 0, 0});
            StructuredViewV1 view{{axis, unit, unit},
                                  mapping,
                                  mapping,
                                  {},
                                  materials,
                                  conductivities,
                                  {internal, zeros, zeros},
                                  adiabatic,
                                  temperatures,
                                  zeros,
                                  0};
            for (bool reverse : {false, true}) {
                conductivities[0][0] = reverse ? 1. : 1e18;
                conductivities[1][0] = reverse ? 1e18 : 1.;
                auto result = check_interfaces(view);
                require(!result.rejected);
                std::size_t checked = 0;
                for (const auto& face : result.actual.at("faces").array_range()) {
                    if (!face.contains("out_lo_W"))
                        continue;
                    ++checked;
                    require(std::abs(face.at("out_lo_W").as<double>() + 16) <= 1e-12);
                    require(std::abs(face.at("out_hi_W").as<double>() - 16) <= 1e-12);
                }
                require(checked == 1);
                require(std::abs(result.actual.at("cell_balance_W")[0].as<double>() + 16) <= 1e-12);
                require(std::abs(result.actual.at("cell_balance_W")[1].as<double>() - 16) <= 1e-12);
            }
        }
        std::vector<double> x{0, 1, 2}, y{0, 1, 2, 3}, z{0, 1, 2, 3, 4};
        std::vector<std::size_t> ids(24);
        std::vector<double> rise(24), source(24);
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t i = 0; i < 2; ++i)
                for (std::size_t k = 0; k < 4; ++k) {
                    auto c = (j * 2 + i) * 4 + k;
                    ids[c] = c;
                    rise[c] = 2 * (static_cast<double>(i) + .5) +
                              4 * (static_cast<double>(j) + .5) + 8 * (static_cast<double>(k) + .5);
                }
        std::vector<BlockV1> blocks{{-1, 0, 0, {0, 0, 0}, {2, 3, 4}}};
        std::vector<std::array<double, 3>> tensor{{1, 2, 4}};
        std::vector<double> gx(24), gy(24), gz(24);
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t i = 0; i < 2; ++i)
                for (std::size_t k = 0; k < 4; ++k) {
                    auto c = (j * 2 + i) * 4 + k;
                    gx[c] = i + 1 < 2 ? 1 : 0;
                    gy[c] = j + 1 < 3 ? 2 : 0;
                    gz[c] = k + 1 < 4 ? 4 : 0;
                }
        std::vector<BoundaryV1> bs;
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t i = 0; i < 2; ++i)
                for (std::size_t k = 0; k < 4; ++k) {
                    std::array<std::size_t, 3> p{i, j, k}, n{2, 3, 4};
                    for (std::size_t a = 0; a < 3; ++a)
                        for (std::size_t side = 0; side < 2; ++side)
                            if (side == 0 ? p[a] == 0 : p[a] + 1 == n[a]) {
                                double t = 300 + rise[(j * 2 + i) * 4 + k];
                                t += (side == 0 ? -1 : 1) * std::array<double, 3>{1, 2, 4}[a];
                                double g = 2 * tensor[0][a];
                                bs.push_back({"dirichlet", t, 0, g, g * (t - 300)});
                            }
                }
        StructuredViewV1 v{
            {x, y, z}, ids, ids, {}, blocks, tensor, {gx, gy, gz}, bs, rise, source, 300};
        blocks[0].input_source_id = 0;
        require(validate(v).rejected);
        std::vector<std::size_t> input_ids{0};
        v.input_block_ids = input_ids;
        require(!validate(v).rejected);
        blocks[0].input_source_id = -1;
        v.input_block_ids = {};
        const auto original_tensor = tensor[0];
        tensor[0][0] = 1e308;
        require(check_interfaces(v).rejected);
        tensor[0] = original_tensor;
        auto r = check_interfaces(v);
        require(!r.rejected);
        require(r.actual.at("faces").size() == 98);
        for (const auto& b : r.actual.at("cell_balance_W").array_range())
            require(b.as<double>() == 0);
        for (const auto& f : r.actual.at("faces").array_range()) {
            if (f.contains("out_lo_W")) {
                auto a = f.at("axis").as<std::size_t>();
                require(f.at("out_lo_W").as<double>() == std::array<double, 3>{-2, -8, -32}[a]);
                require(f.at("out_hi_W").as<double>() == std::array<double, 3>{2, 8, 32}[a]);
            } else {
                require(f.at("diagonal_difference").as<double>() == 0);
                require(f.at("rhs_difference").as<double>() == 0);
            }
        }
        // Mixed boundaries with independent, exactly representable diagonal/RHS inputs.
        for (std::size_t b = 0; b < bs.size(); ++b) {
            if (b % 3 == 0)
                bs[b] = {"convection",
                         308,
                         bs[b].diagonal_W_K,
                         bs[b].diagonal_W_K / 2,
                         bs[b].diagonal_W_K * 4};
            else if (b % 3 == 1)
                bs[b] = {"adiabatic", 300, 0, 0, 0};
        }
        r = check_interfaces(v);
        require(!r.rejected);
        std::size_t boundary_count = 0;
        for (const auto& f : r.actual.at("faces").array_range())
            if (f.contains("diagonal_difference")) {
                ++boundary_count;
                require(f.at("diagonal_difference").as<double>() == 0);
                require(f.at("rhs_difference").as<double>() == 0);
            }
        require(boundary_count == bs.size());
        ids[1] = 0;
        require(validate(v).rejected);
        ids[1] = 1;
        blocks.push_back(blocks[0]);
        v.blocks = blocks;
        require(validate(v).rejected);
        blocks.pop_back();
        v.blocks = blocks;
        z[1] = 0;
        require(validate(v).rejected);
        z[1] = 1;
        auto affine = execute(ObjectV1::parse(
            R"({"schema":"layer-check-test/1","operation":"affine","data":{"gradient":[2,4,8],"tensor_diag":[1,2,4],"reference_K":300,"bounds":[0,2,0,3,0,4]}})"));
        require(affine.actual.at("outward_W")[0].as<double>() == 24);
        require(affine.actual.at("outward_W")[4].as<double>() == 192);
        auto invalid_interface = ObjectV1::parse(
            R"({"z":[0,1,2],"reference_K":300,"left_K":304,"right_K":312,"k_left":-4,"k_right":4})");
        require(check_interfaces(invalid_interface).rejected);
        bool rejected = false;
        try {
            (void)parse_request("{\"a\":1,\"\\u0061\":2}");
        } catch (...) {
            rejected = true;
        }
        require(rejected);
        std::cout
            << "structured: 24 cells, 98 implicit faces, all sides and per-cell balances checked\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
