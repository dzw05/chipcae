#include "chipcae/mesh/background/tensor_grid.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

using namespace chipcae::mesh;
template <class T>
T checked(Expected<T> result) {
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}

int main(int argc, char** argv) {
    try {
        if (argc != 4)
            throw std::runtime_error("usage: assembly_mesh_audit stack schema polyset");
        auto stack = checked(load_stack(argv[1], argv[2]));
        double dz = 1e9;
        for (const auto& layer : stack.layers)
            dz = std::min(dz, layer.thickness / layer.n_elem_min);
        // Refine the discretization only; retain all physical interfaces and geometry.
        for (auto& layer : stack.layers) {
            layer.n_elem_min = static_cast<Local>(std::ceil(layer.thickness / dz));
            std::cout << "Z_DIVISIONS " << layer.name << ' ' << layer.n_elem_min << '\n';
        }
        const auto poly = checked(read_polyset(argv[3]));
        GridOptions options;
        options.nx = 16;
        options.ny = 16;
        options.levels = 1;
        options.cell_budget = 2000000;
        const auto mesh = checked(build_tensor_grid(stack, options, poly));
        std::map<std::string, std::size_t> cells;
        std::map<std::string, double> volumes;
        using Face = std::array<Local, 4>;
        std::map<Face, std::string> faces;
        std::map<std::pair<std::string, std::string>, std::size_t> links;
        for (std::size_t e = 0; e < mesh.attribute.size(); ++e) {
            const auto& attr =
                mesh.attr_table.entries.at(static_cast<std::size_t>(mesh.attribute[e] - 1));
            std::string body;
            for (const auto& [name, id] : mesh.attr_table.bodies)
                if (id == attr.body)
                    body = name;
            ++cells[body];
            std::array<double, 3> lo{1e9, 1e9, 1e9}, hi{-1e9, -1e9, -1e9};
            for (std::size_t n = 0; n < 8; ++n) {
                const auto v = static_cast<std::size_t>(mesh.hex.at(e * 8 + n));
                for (std::size_t a = 0; a < 3; ++a) {
                    lo[a] = std::min(lo[a], mesh.vertices.at(3 * v + a));
                    hi[a] = std::max(hi[a], mesh.vertices.at(3 * v + a));
                }
            }
            volumes[body] += (hi[0] - lo[0]) * (hi[1] - lo[1]) * (hi[2] - lo[2]);
            for (const std::size_t offset : {0U, 4U}) {
                Face face;
                for (std::size_t n = 0; n < 4; ++n)
                    face[n] = mesh.hex.at(e * 8 + offset + n);
                std::sort(face.begin(), face.end());
                auto [it, inserted] = faces.emplace(face, body);
                if (!inserted && it->second != body)
                    ++links[std::minmax(it->second, body)];
            }
            if (body == "host_si.bond" &&
                attr.material != mesh.attr_table.materials.at("air_opening_reg"))
                throw std::runtime_error("air cell material mismatch");
        }
        std::cout.precision(17);
        for (const auto& [body, count] : cells)
            std::cout << "CELLS " << body << ' ' << count << " volume_m3 " << volumes[body] << '\n';
        for (const auto& [pair, count] : links)
            std::cout << "SHARED_Z_FACES " << pair.first << ' ' << pair.second << ' ' << count
                      << '\n';
        for (const auto& body : {"host_si.bond", "host_si", "tim", "lid", "ihp_adh"})
            if (cells[body] == 0)
                throw std::runtime_error(std::string("missing body cells: ") + body);
        for (const auto& pair : {std::pair<std::string, std::string>{"host_si.bond", "host_si"},
                                 {"host_si", "tim"},
                                 {"tim", "lid"}})
            if (links[std::minmax(pair.first, pair.second)] == 0)
                throw std::runtime_error("missing upper/air shared faces");
        bool lower = false;
        for (const auto& [pair, count] : links)
            if (count > 0 && (pair.first == "host_si.bond" || pair.second == "host_si.bond") &&
                pair.first != "host_si" && pair.second != "host_si")
                lower = true;
        if (!lower)
            throw std::runtime_error("air has no board-side shared faces");
        std::cout << "PASS mesh air and upper/lower adjacency; lower via air assumption\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
