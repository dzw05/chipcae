#include "chipcae/solvers/struct_thermal/mapped_file.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace chipcae::solvers::struct_thermal;
namespace {
void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
struct Scratch {
    std::filesystem::path path;
    Scratch() {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("chipcae-mapped-" + std::to_string(stamp));
        check(std::filesystem::create_directory(path), "scratch directory");
    }
    ~Scratch() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};
} // namespace
int main() try {
    Scratch dir;
    Problem p;
    p.x = {0, .001, .003};
    p.y = {0, .002};
    p.z = {0, .0001, .0002, .0004};
    p.materials = {{Tensor::diag3, {1, 2, 3}}, {Tensor::diag3, {100, 100, 100}}};
    p.material = {0, 1, 0, 1, 0, 1};
    p.direction = {0, 1, 0, 0, 0, 1};
    auto file = dir.path / "mapped.txt";
    check(bool(write_mapped_file(file, p)), "write");
    auto r = read_mapped_file(file);
    check(bool(r), "read");
    check(r.value().x == p.x && r.value().y == p.y && r.value().z == p.z &&
              r.value().material == p.material && r.value().direction == p.direction,
          "lossless roundtrip");
    check(r.value().sources.empty() && r.value().surface_sources.empty() &&
              r.value().boundaries.empty(),
          "mapping invented conditions");
    check(!write_mapped_file(file, p), "overwrote mapping");
    auto invalid = [&](Problem q) {
        check(!write_mapped_file(dir.path / "bad.txt", q), "invalid mapping accepted");
    };
    auto q = p;
    q.material[0] = 99;
    invalid(q);
    q = p;
    q.x[1] = q.x[0];
    invalid(q);
    q = p;
    q.materials[0].k[0] = -1;
    invalid(q);
    q = p;
    q.direction[0] = 2;
    invalid(q);
    q = p;
    q.direction.pop_back();
    invalid(q);
    q = p;
    q.surface_sources.push_back({{0, 0, 0}, {.001, .002, 0}, 30});
    invalid(q);
    q = p;
    q.boundaries.resize(6);
    invalid(q);
    // Independently authored text exercises corrupt input, not just our writer.
    for (auto text :
         {"chipcae.mapped-problem/2\n",
          "chipcae.mapped-problem/1\nscalar\n999999999 999999999 999999999\n",
          "chipcae.mapped-problem/1\nscalar\n1 1 1\n0 1 0 1 0 1\n1\n1 1 1\n99\n0\n0\n",
          "chipcae.mapped-problem/1\nscalar\n1 1 1\n0 1 0 1 0 1\n1\n1 1 1\n0\n0\n1\n",
          "chipcae.mapped-problem/1\nscalar\n1 1 1\n0 1 0 1 0 1\n1\n1 1 1\n0\n1\n2\n",
          "chipcae.mapped-problem/1\nscalar\n1 1 1\n0 nan 0 1 0 1\n1\n1 1 1\n0\n0\n0\n",
          "chipcae.mapped-problem/1\nscalar\n1 1 1\n0 1 0 1 0 1\n1\n1 1 1\n0\n0\n0\ntrailing"}) {
        std::ofstream out(dir.path / "corrupt.txt");
        out << text;
        out.close();
        check(!read_mapped_file(dir.path / "corrupt.txt"), "corrupt mapping accepted");
    }
    check(!read_mapped_file(dir.path / "missing.txt"), "missing file accepted");
    std::cout << "mapped_problem lossless native order and rejection controls PASS\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
