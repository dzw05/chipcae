// Exercise private product interfaces without exporting a new core API.
#define main struct_thermal_product_main
#include "../src/product.cpp"
#undef main
#include <sstream>

namespace {
std::string bytes(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
template <class Range>
void values(std::ostream& out, const Range& range) {
    out << range.size() << ':';
    for (auto value : range)
        out << +value << ',';
    out << ';';
}
std::string snapshot(const Frame& f, const Problem& p) {
    std::ostringstream out;
    out << std::hexfloat;
    values(out, f.size);
    values(out, f.boundary);
    out << f.power_W << ',' << f.direction_count;
    for (const auto& axis : f.axis)
        values(out, axis);
    values(out, f.temperature);
    for (const auto& [name, die] : f.dies) {
        out << name << ':';
        values(out, die.lo);
        values(out, die.hi);
        out << die.report << ',' << die.direction_count << ';';
    }
    values(out, p.x);
    values(out, p.y);
    values(out, p.z);
    for (const auto& material : p.materials) {
        out << int(material.tensor) << ':';
        values(out, material.k);
    }
    values(out, p.material);
    values(out, p.direction);
    for (const auto& source : p.sources) {
        values(out, source.lo);
        values(out, source.hi);
        out << source.watts << ';';
    }
    out << p.bottom_K << ',' << p.ambient_K << ',' << p.h;
    return out.str();
}
} // namespace

int main(int argc, char** argv) try {
    require(argc == 4, "expected mode input output");
    const std::string mode = argv[1];
    if (mode == "limit") {
        try {
            Reader oversized(std::string(std::size_t(max_field_bytes) + 1, ' '));
        } catch (const std::invalid_argument& e) {
            require(std::string_view(e.what()) == "file too large", "wrong limit error");
            return 0;
        }
        throw std::runtime_error("oversized bytes accepted");
    }
    Options o;
    std::cout << std::setprecision(17);
    if (mode == "path") {
        run(argv[2], argv[3], o);
        return 0;
    }
    Reader disk(argv[2]);
    auto df = grid(disk, o.max_cells);
    auto dp = problem(disk, df, o.max_cells);
    Reader memory(bytes(argv[2]));
    auto mf = grid(memory, o.max_cells);
    auto mp = problem(memory, mf, o.max_cells);
    require(snapshot(df, dp) == snapshot(mf, mp), "Frame/Problem bytes differ");
    if (mode == "overwrite") {
        std::ofstream changed(argv[2]);
        changed << "invalid replacement";
    } else if (mode == "delete") {
        require(std::filesystem::remove(argv[2]), "cannot remove input");
    }
    if (mode == "disk-object")
        run(df, dp, argv[3], o);
    else
        run(mf, mp, argv[3], o);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
