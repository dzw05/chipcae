#define main struct_thermal_product_main
#include "../src/product.cpp"
#undef main

// Synthetic only: 298.15、1000、30：历史硬编码，非签认值。
namespace {
const std::string mesh = "chipcae.native-input/2 1 1 1 0 1 0 1 0 1 scalar 1 1 1 1 0 0 0 ";
const std::string legacy = "legacy 300 300 2 ";
const std::string faces = "explicit6 xmin adiabatic xmax adiabatic ymin adiabatic ymax adiabatic "
                          "zmin adiabatic zmax convective 300 2 ";
const std::string die = "1 D 0 0 0 1 1 1 0";
const std::string surface = "S D zmin 0 0 0 1 1 0 30 ";
std::string input(const std::string& boundary = legacy,
                  const std::string& volumes = "0 ",
                  const std::string& surfaces = "0 ",
                  const std::string& dies = die) {
    return mesh + boundary + volumes + surfaces + dies;
}
void parse(const std::string& text, bool reject_solve = false) {
    Reader in{std::string(text)};
    auto f = grid(in, default_max_cells);
    auto p = problem(in, f, default_max_cells);
    require(f.native.v2, "missing version metadata");
    require(f.native.volumes.size() == p.sources.size(), "lost volume inventory");
    for (const auto& source : f.native.volumes)
        require(!source.id.empty() && f.dies.contains(source.target_die_id),
                "lost source identity");
    for (const auto& source : f.native.surfaces)
        require(!source.id.empty() && f.dies.contains(source.target_die_id) && source.face >= 0,
                "lost surface identity");
    if (f.native.explicit6) {
        require(f.native.boundaries[0].kind == "adiabatic" ||
                    f.native.boundaries[0].temperature_K > 0,
                "lost boundary parameters");
    } else {
        require(f.native.boundaries[4].kind == "fixed" &&
                    f.native.boundaries[5].kind == "convective" &&
                    std::abs(f.native.boundaries[5].h - p.h) < 1e-12,
                "lost legacy boundaries");
    }
    if (reject_solve) {
        try {
            run(f, p, "must-not-be-created.field", Options{});
        } catch (const std::invalid_argument& e) {
            require(std::string_view(e.what()) == "v2 boundary/surface solve not implemented",
                    "wrong solve rejection");
            require(!std::filesystem::exists("must-not-be-created.field"), "created output");
            return;
        }
        throw std::runtime_error("unsupported solve accepted");
    }
}
void bad(const std::string& name, const std::string& text, const std::string& reason = "") {
    try {
        parse(text);
    } catch (const std::invalid_argument& e) {
        if (!reason.empty() && std::string_view(e.what()) != reason)
            throw std::runtime_error(name + ": wrong error: " + e.what());
        std::cout << name << ": rejected\n";
        return;
    }
    throw std::runtime_error(name + ": accepted invalid input");
}
} // namespace

int main() try {
    {
        Reader in(input(faces, "1 V D 0 0 0 1 1 1 18 ", "1 " + surface));
        auto f = grid(in, default_max_cells);
        auto p = problem(in, f, default_max_cells);
        require(f.native.explicit6 && f.native.volumes.size() == 1 &&
                    f.native.surfaces.size() == 1 && f.dies.contains("D"),
                "lost v2 inventory");
        require(f.native.volumes[0].id == "V" && f.native.volumes[0].target_die_id == "D" &&
                    f.native.surfaces[0].id == "S" && f.native.surfaces[0].target_die_id == "D" &&
                    f.native.surfaces[0].face == 4,
                "changed v2 source identity or receiver");
        require(std::abs(p.sources[0].watts - 18) < 1e-12 &&
                    std::abs(f.native.surfaces[0].region.watts - 30) < 1e-12,
                "changed v2 source power");
        for (std::size_t face = 0; face < 5; ++face)
            require(f.native.boundaries[face].kind == "adiabatic", "lost adiabatic face");
        const auto& top = f.native.boundaries[5];
        require(top.kind == "convective" && std::abs(top.temperature_K - 300) < 1e-12 &&
                    std::abs(top.h - 2) < 1e-12,
                "lost Robin parameters");
    }
    bad("old face spelling",
        input("explicit6 -x fixed 300 xmax adiabatic ymin adiabatic ymax adiabatic zmin adiabatic "
              "zmax adiabatic "));
    parse(input());
    parse(input(faces, "0 ", "1 " + surface), true);
    parse(input(faces));
    parse(input(legacy, "0 ", "1 " + surface), true);
    parse(input("explicit6 xmin fixed 300 xmax adiabatic ymin adiabatic ymax adiabatic "
                "zmin adiabatic zmax adiabatic "));
    // Interior die faces are valid; they are not restricted to domain boundaries.
    parse("chipcae.native-input/2 2 1 1 0 1 2 0 1 0 1 scalar 1 1 1 1 0 0 0 0 0 " + legacy +
              "0 1 interior B xmin 1 0 0 1 1 1 30 2 A 0 0 0 1 1 1 0 B 1 0 0 2 1 1 1",
          true);
    parse(input(legacy, "0 ", "1 S D xmin 0 0 0 0 1 1 30 "), true);
    parse(input(legacy, "0 ", "1 S D xmax 1 0 0 1 1 1 30 "), true);
    parse(input(legacy, "0 ", "1 S D ymin 0 0 0 1 0 1 30 "), true);
    parse(input(legacy, "0 ", "1 S D ymax 0 1 0 1 1 1 30 "), true);
    parse(input(legacy, "0 ", "1 S D zmax 0 0 1 1 1 1 30 "), true);
    for (const auto& scale : {"1e200", "1e-200"}) {
        const std::string huge = "chipcae.native-input/2 1 1 1 0 " + std::string(scale) + " 0 " +
                                 scale + " 0 1 scalar 1 1 1 1 0 0 0 ";
        bad(std::string("surface area ") + scale,
            huge + legacy + "0 1 S D zmin 0 0 0 " + scale + " " + scale + " 0 30 " + die);
    }
    bad("surface density overflow", input(legacy, "0 ", "1 S D zmin 0 0 0 1e-200 1e-100 0 1e300 "));
    bad("surface coordinate nonfinite", input(legacy, "0 ", "1 S D zmin nan 0 0 1 1 0 30 "));
    bad("surface missing id", input(legacy, "0 ", "1 D zmin 0 0 0 1 1 0 30 "));
    bad("surface empty id", input(legacy, "0 ", "1 \"\" D zmin 0 0 0 1 1 0 30 "));
    bad("surface oversized id",
        input(legacy, "0 ", "1 " + std::string(97, 's') + " D zmin 0 0 0 1 1 0 30 "));
    bad("die invalid id", input(legacy, "0 ", "0 ", "1 D! 0 0 0 1 1 1 0"));
    parse(input(legacy, "0 ", "0 ", "1 " + std::string(96, 'd') + " 0 0 0 1 1 1 0"));
    bad("die zero count", input(legacy, "0 ", "0 ", "0"));
    bad("die invalid box", input(legacy, "0 ", "0 ", "1 D 0 0 0 2 1 1 0"));
    bad("die invalid report", input(legacy, "0 ", "0 ", "1 D 0 0 0 1 1 1 1"));
    for (bool surface_budget : {false, true}) {
        std::ostringstream large;
        large << "chipcae.native-input/2 300 300 1 ";
        for (int d = 0; d < 2; ++d)
            for (int i = 0; i <= 300; ++i)
                large << i << ' ';
        large << "0 1 scalar 1 1 1 1 ";
        for (int i = 0; i < 90000; ++i)
            large << "0 ";
        large << "0 ";
        for (int i = 0; i < 90000; ++i)
            large << "0 ";
        large << legacy << (surface_budget ? "0 279 " : "279 ");
        for (int i = 0; i < 279; ++i) {
            large << 'S' << i << " D ";
            if (surface_budget)
                large << "zmin ";
            // Distinct, almost identical rectangles avoid the duplicate check.
            large << std::setprecision(17) << double(i) * 1e-6 << " 0 0 300 300 "
                  << (surface_budget ? "0 " : "1 ") << "1 ";
        }
        if (!surface_budget)
            large << "0 ";
        large << "1 D 0 0 0 300 300 1 0";
        bad(surface_budget ? "surface overlap budget" : "volume overlap budget",
            large.str(),
            "too many source intersections");
    }
    bad("source missing id", input(legacy, "1 D 0 0 0 1 1 1 1 "));
    bad("source empty id", input(legacy, "1 \"\" D 0 0 0 1 1 1 1 "));
    bad("source invalid id", input(legacy, "1 S! D 0 0 0 1 1 1 1 "));
    bad("source oversized id", input(legacy, "1 " + std::string(97, 's') + " D 0 0 0 1 1 1 1 "));
    parse(input(legacy, "1 " + std::string(96, 's') + " D 0 0 0 1 1 1 1 "));
    bad("duplicate volume id", input(legacy, "2 S D 0 0 0 1 1 1 1 S D 0 0 0 1 1 1 1 "));
    bad("cross inventory duplicate", input(legacy, "1 S D 0 0 0 1 1 1 1 ", "1 " + surface));
    bad("duplicate surface id", input(legacy, "0 ", "2 " + surface + surface));
    bad("dangling volume target", input(legacy, "1 S X 0 0 0 1 1 1 1 "));
    bad("dangling surface target", input(legacy, "0 ", "1 S X zmin 0 0 0 1 1 0 30 "));
    bad("empty target", input(legacy, "1 S \"\" 0 0 0 1 1 1 1 "));
    bad("die missing id", input(legacy, "0 ", "0 ", "1 0 0 0 1 1 1 0"));
    bad("die empty id", input(legacy, "0 ", "0 ", "1 \"\" 0 0 0 1 1 1 0"));
    bad("die oversized id",
        input(legacy, "0 ", "0 ", "1 " + std::string(97, 'd') + " 0 0 0 1 1 1 0"));
    bad("duplicate die id",
        "chipcae.native-input/2 2 1 1 0 1 2 0 1 0 1 scalar 1 1 1 1 0 0 0 0 0 " + legacy +
            "0 0 2 D 0 0 0 1 1 1 0 D 1 0 0 2 1 1 1");
    bad("surface normal mismatch", input(legacy, "0 ", "1 S D zmin 0 0 0 1 1 1 30 "));
    bad("surface zero tangent", input(legacy, "0 ", "1 S D zmin 0 0 0 0 1 0 30 "));
    bad("surface negative tangent", input(legacy, "0 ", "1 S D zmin 1 0 0 0 1 0 30 "));
    for (const auto& power : {"0", "-1", "nan", "inf", "1e309"})
        bad(std::string("surface power ") + power,
            input(legacy, "0 ", std::string("1 S D zmin 0 0 0 1 1 0 ") + power + " "));
    bad("surface invalid face", input(legacy, "0 ", "1 S D z 0 0 0 1 1 0 30 "));
    bad("surface off grid", input(legacy, "0 ", "1 S D zmin 0 0 0.5 1 1 0.5 30 "));
    bad("surface wrong die face", input(legacy, "0 ", "1 S D zmax 0 0 0 1 1 0 30 "));
    bad("surface outside die", input(legacy, "0 ", "1 S D zmin 0 0 0 2 1 0 30 "));
    bad("duplicate rectangle", input(legacy, "0 ", "2 " + surface + "T D zmin 0 0 0 1 1 0 30 "));
    bad("source total budget", input(legacy, "100001 "));
    bad("surface total budget", input(legacy, "1 S D 0 0 0 1 1 1 1 ", "100000 "));
    bad("volume geometry", input(legacy, "1 S D 0 0 0 0 1 1 1 "));
    bad("volume power", input(legacy, "1 S D 0 0 0 1 1 1 -1 "));
    bad("boundary missing face",
        input("explicit6 xmin adiabatic xmax adiabatic ymin adiabatic ymax adiabatic zmin fixed "
              "300 "));
    bad("boundary extra face", input(faces + "zmax fixed 300 "));
    bad("boundary wrong order",
        input("explicit6 xmax fixed 300 xmin adiabatic ymin adiabatic ymax adiabatic zmin "
              "adiabatic zmax "
              "adiabatic "));
    bad("boundary invalid kind",
        input("explicit6 xmin robin 300 2 xmax adiabatic ymin adiabatic ymax adiabatic zmin "
              "adiabatic zmax "
              "adiabatic "));
    bad("all adiabatic",
        input("explicit6 xmin adiabatic xmax adiabatic ymin adiabatic ymax adiabatic zmin "
              "adiabatic zmax "
              "adiabatic "));
    for (const auto& value : {"0", "-1", "nan", "inf"}) {
        bad(std::string("boundary K ") + value,
            input("explicit6 xmin fixed " + std::string(value) +
                  " xmax adiabatic ymin adiabatic ymax adiabatic zmin adiabatic zmax adiabatic "));
        bad(std::string("boundary h ") + value,
            input("explicit6 xmin convective 300 " + std::string(value) +
                  " xmax adiabatic ymin adiabatic ymax adiabatic zmin adiabatic zmax adiabatic "));
    }
    bad("mixed legacy explicit", input(legacy + faces));
    bad("mixed explicit legacy", input(faces + legacy));
    bad("unknown boundary mode", input("other 300 300 2 "));
    bad("extra adiabatic parameter",
        input("explicit6 xmin adiabatic 300 xmax adiabatic ymin adiabatic ymax adiabatic zmin "
              "adiabatic zmax "
              "fixed 300 "));
    bad("trailing data", input() + " extra", "trailing data");
    bad("unsupported trailing data",
        input(faces, "0 ", "1 " + surface) + " extra",
        "trailing data");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
