#define main struct_thermal_product_main
#include "../src/product.cpp"
#undef main

std::pair<Frame, Problem> fixture(bool split,
                                  double lo,
                                  double hi,
                                  double watts,
                                  bool signed_point = false,
                                  bool compat = true,
                                  bool surface = false) {
    std::ostringstream text;
    text << "chipcae.native-input/2 " << (split ? "2 1 1 0 .3 1 " : "1 1 1 0 1 ")
         << "0 1 0 1 scalar 1 1 1 1 " << (split ? "0 0 0 0 0 " : "0 0 0 ")
         << "explicit6 xmin adiabatic xmax adiabatic ymin adiabatic ymax adiabatic "
            "zmin fixed 300 zmax convective 300 2 "
         << (surface ? "0 1 S D zmax " : "1 S D ") << lo << (surface ? " 0 1 " : " 0 0 ") << hi
         << " 1 1 " << watts << (surface ? " 1 D 0 0 0 " : " 0 1 D 0 0 0 ") << (split ? 2 : 1)
         << " 1 1 0 ";
    if (signed_point)
        text << "srcgeom/1 report_points 1 D .2 .2 .2 synthetic-receipt end ";
    Reader in(text.str());
    auto f = grid(in, default_max_cells);
    f.native.compat_srcgeom = compat;
    auto p = problem(in, f, default_max_cells);
    return {f, p};
}
Frame solved(
    bool split, double lo, double hi, double watts, bool point = false, bool surface = false) {
    auto [f, p] = fixture(split, lo, hi, watts, point, true, surface);
    run(f, p, "srcgeom.field", Options{});
    return load("srcgeom.field", default_max_cells);
}
std::vector<std::string> row(const Frame& a, const Frame& b) {
    std::ostringstream out;
    auto* previous = std::cout.rdbuf(out.rdbuf());
    compare(a, b, "D", 1e-6, false);
    std::cout.rdbuf(previous);
    std::istringstream csv(out.str());
    std::string line, value;
    std::getline(csv, line);
    std::getline(csv, line);
    std::istringstream fields(line);
    std::vector<std::string> result;
    while (std::getline(fields, value, ','))
        result.push_back(value);
    return result;
}
int main(int argc, char** argv) try {
    std::cout << std::setprecision(17);
    Kokkos::ScopeGuard guard;
    const std::string mode = argc > 1 ? argv[1] : "moved";
    auto bytes = [](const std::string& path) {
        std::ifstream in(path);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    if (mode == "legacy") {
        const auto dir = std::filesystem::path(argv[2]);
        const auto old = bytes((dir / "parent-bc6-1.field").string());
        auto a = load((dir / "parent-bc6-1.field").c_str(), default_max_cells);
        save(a, "srcgeom.field");
        require(bytes("srcgeom.field") == old, "parent byte roundtrip changed");
        auto [f, p] = fixture(false, 0, 1, 30, false, false);
        run(f, p, "srcgeom.field", Options{});
        require(bytes("srcgeom.field") == old, "default solve differs from parent");
        auto b = load((dir / "parent-bc6-1-power.field").c_str(), default_max_cells);
        std::ostringstream out, err;
        auto* cout_old = std::cout.rdbuf(out.rdbuf());
        auto* cerr_old = std::cerr.rdbuf(err.rdbuf());
        compare(a, b, "D", 1e-6, false);
        std::cout.rdbuf(cout_old);
        std::cerr.rdbuf(cerr_old);
        require(out.str() == bytes((dir / "parent-bc6-1-power.csv").string()),
                "parent CSV changed");
        require(err.str() == "HINT GEOMETRY_UNVERIFIED: both fields lack srcgeom/1; source "
                             "movement cannot be excluded\n",
                "hint changed");
        require(row(a, a).back() == "UNCHANGED", "old unchanged classification");
        b.native.volumes[0].id = "other";
        require(row(a, b).back() == "SOURCE_SET_CHANGED", "old source identity");
    } else if (mode == "mixed") {
        auto a = solved(false, 0, 1, 30);
        for (double watts : {30., 31.}) {
            auto b = solved(false, 0, 1, watts);
            b.native.source_geometry = false;
            require(row(a, b).back() == "SOURCE_GEOMETRY_INSUFFICIENT" &&
                        row(b, a).back() == "SOURCE_GEOMETRY_INSUFFICIENT",
                    "mixed classification");
            b.native.volumes[0].id = "other";
            require(row(a, b).back() == "SOURCE_SET_CHANGED" &&
                        row(b, a).back() == "SOURCE_SET_CHANGED",
                    "mixed identity priority");
        }
    } else if (mode == "gating") {
        bool rejected = false;
        try {
            (void)fixture(false, 0, 1, 30, true, false);
        } catch (const std::invalid_argument& e) {
            rejected = std::string_view(e.what()) == "trailing data";
        }
        require(rejected, "default mode accepted tail");
        auto [f, p] = fixture(false, 0, 1, 30, false, true);
        require(f.report_points.empty(), "absent tail inferred point");
    } else if (mode == "moved" || mode == "power") {
        auto a = solved(true, 0, .3, 30);
        auto b = solved(
            true, mode == "power" ? 0 : .3, mode == "power" ? .3 : 1, mode == "power" ? 31 : 30);
        require(row(a, b).back() == (mode == "power" ? "POWER_REVISION" : "SOURCE_MOVED"),
                "incorrect source revision after solve/save/reload");
        if (mode == "moved") {
            auto surface_a = solved(true, 0, .3, 30, false, true);
            auto surface_b = solved(true, .3, .6, 30, false, true);
            require(row(surface_a, surface_b).back() == "SOURCE_MOVED",
                    "same ID, same face, same 30 W surface translation");
            b = solved(true, .3, 1, 31);
            require(row(a, b).back() == "SOURCE_MOVED", "move must take priority over power");
        }
    } else if (mode == "codec") {
        auto a = solved(false, .12345678901234566, .8765432109876543, 30, true);
        auto content = [] {
            std::ifstream in("srcgeom.field");
            return std::string(std::istreambuf_iterator<char>(in), {});
        };
        auto original = content();
        save(a, "srcgeom.field");
        require(content() == original, "lossy source geometry or point roundtrip");
        auto reject = [&](std::string from, std::string to) {
            auto malformed = original;
            const auto at = malformed.find(from);
            require(at != std::string::npos, "bad rejection fixture");
            malformed.replace(at, from.size(), to);
            {
                std::ofstream out("srcgeom.field");
                out << malformed;
            }
            bool rejected = false;
            try {
                (void)load("srcgeom.field", default_max_cells);
            } catch (const std::invalid_argument&) {
                rejected = true;
            }
            require(rejected, "accepted malformed geometry/point segment");
        };
        reject("srcgeom/1", "srcgeom/2");
        reject("srcgeom/1\nS", "srcgeom/1\nother");
        reject("report_points 1", "S 0 0 0 1 1 1 report_points 1");
        reject("report_points 1", "");
        reject("volume -", "surface zmin");
        auto order = a;
        order.dies.emplace("E", order.dies.at("D"));
        for (const std::string ids :
             {"E .2 .2 .2 receipt D .2 .2 .2 receipt", "D .2 .2 .2 receipt D .2 .2 .2 receipt"}) {
            Reader in("report_points 2 " + ids);
            bool rejected = false;
            try {
                read_report_points(in, order);
            } catch (const std::invalid_argument&) {
                rejected = true;
            }
            require(rejected, "accepted report point order/duplicate");
        }
        const auto geometry_at = original.find("srcgeom/1\nS ");
        require(geometry_at != std::string::npos, "missing source geometry");
        const auto value_at = geometry_at + std::string("srcgeom/1\nS ").size();
        const auto first_value = original.substr(value_at, original.find(' ', value_at) - value_at);
        reject("srcgeom/1\nS " + first_value, "srcgeom/1\nS nan");
        reject("srcgeom/1\nS " + first_value, "srcgeom/1\nS -1");
        reject("report_points 1", "report_points 2");
        reject("D 0.20000000000000001", "E 0.20000000000000001");
        reject("D 0.20000000000000001", "D 0");
        auto receipt = original;
        receipt.replace(receipt.find("synthetic-receipt"),
                        std::string("synthetic-receipt").size(),
                        "bad/receipt");
        {
            std::ofstream out("srcgeom.field");
            out << receipt;
        }
        auto receipt_frame = load("srcgeom.field", default_max_cells);
        save(receipt_frame, "srcgeom.field");
        require(content() == receipt, "receipt token was not preserved");
        reject("end", "end trailing");
        auto multi = a;
        auto second = multi.native.volumes.front();
        second.id = "T";
        multi.native.volumes.push_back(second);
        multi.power_W += second.region.watts;
        save(multi, "srcgeom.field");
        original = content();
        (void)load("srcgeom.field", default_max_cells);
        const auto start = original.find("srcgeom/1\n") + std::string("srcgeom/1\n").size();
        const auto middle = original.find('\n', start) + 1;
        const auto end = original.find('\n', middle) + 1;
        const auto first = original.substr(start, middle - start);
        const auto second_line = original.substr(middle, end - middle);
        reject(first + second_line, second_line + first);
        // Older bc6/1 fields remain readable and byte stable. Their geometry is unknown.
        a.report_points.clear();
        a.native.source_geometry = false;
        save(a, "srcgeom.field");
        const auto old = content();
        auto loaded = load("srcgeom.field", default_max_cells);
        save(loaded, "srcgeom.field");
        require(content() == old, "bc6/1 bytes changed");
        require(std::string_view(revision(loaded, loaded)) == "UNCHANGED",
                "old inventory must not claim known geometry");
    } else {
        auto a = solved(false, 0, 1, 30, true);
        auto b = solved(true, 0, 1, 30, true);
        a.temperature = {310};
        b.temperature = {311, 322};
        // The old midpoint algorithm samples the second B cell; the signed .2 is in the first.
        require(std::abs(*b.sample(b.dies.at("D"), a.center(0)) - 322) < 1e-12,
                "test cannot distinguish midpoint remapping");
        if (mode == "remap") {
            auto values = row(a, b);
            require(std::abs(std::stod(values.at(12)) - 310) < 1e-12 &&
                        std::abs(std::stod(values.at(13)) - 311) < 1e-12 &&
                        std::abs(std::stod(values.at(14)) - 1) < 1e-12,
                    "signed point was replaced by A cell midpoint");
            b.native.source_geometry = false;
            require(std::abs(std::stod(row(a, b).at(13)) - 311) < 1e-12, "old B remap");
        } else if (mode == "missing") {
            auto absent = a;
            absent.report_points.clear();
            require(row(absent, b).at(13) == "POINT_MISSING", "missing A signoff replaced");
            b.report_points.clear();
            for (double edge : {.2, .25}) {
                b.axis[0][0] = edge; // exactly on a face, then outside the domain
                b.native.volumes[0].region.lo[0] = edge;
                save(b, "srcgeom.field");
                auto values = row(a, load("srcgeom.field", default_max_cells));
                require(values.at(13) == "POINT_MISSING" && values.at(14) == "POINT_MISSING",
                        "unmappable signed point must be missing");
            }
        }
    }
    std::filesystem::remove("srcgeom.field");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
