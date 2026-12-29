#define main struct_thermal_product_main
#include "../src/product.cpp"
#undef main

// D3 steady-thermal chain checks. Every fixture here is synthetic (rectangular column,
// k=2, 30 W, h=1000, 298.15 K); none of it is real engineering input.
namespace {
namespace fs = std::filesystem;

std::string column(const std::string& sources, int flags = 3, double width = 1) {
    std::ostringstream t;
    const int n = 16;
    t << std::setprecision(17) << "chipcae.native-input/2 1 1 " << n << " 0 " << width << " 0 "
      << width << ' ';
    for (int i = 0; i <= n; ++i)
        t << double(i) / n << ' ';
    t << "scalar 1 2 2 2 ";
    for (int i = 0; i < n; ++i)
        t << "0 ";
    t << flags << ' ';
    for (int i = 0; i < n; ++i)
        t << (i < flags ? "1 " : "0 ");
    t << "explicit6 xmin adiabatic xmax adiabatic ymin adiabatic ymax adiabatic "
         "zmin adiabatic zmax convective 298.15 1000 "
      << sources << " 1 D 0 0 0 1 1 " << n << " 0";
    return t.str();
}
const std::string surface_only = "0 1 S D zmin 0 0 0 1 1 0 30";

void write(const fs::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}
std::string hex(const fs::path& path) {
    return chipcae::io::file_sha256(path)->hex;
}
struct Captured {
    std::string err;
    bool ok = true;
    std::string what;
};
Captured solve_cli(const fs::path& input, const fs::path& field, const char* binding) {
    std::ostringstream err, out;
    auto* e = std::cerr.rdbuf(err.rdbuf());
    auto* o = std::cout.rdbuf(out.rdbuf());
    Captured c;
    try {
        Options opt;
        opt.op = Operator::sparse;
        run(input.c_str(), field.c_str(), opt, binding);
    } catch (const std::exception& x) {
        c.ok = false;
        c.what = x.what();
    }
    std::cerr.rdbuf(e);
    std::cout.rdbuf(o);
    c.err = err.str();
    return c;
}
double value_after(const std::string& text, const std::string& key) {
    auto at = text.find(key);
    require(at != std::string::npos, "missing readback field");
    return std::stod(text.substr(at + key.size()));
}
void close(double a, double b) {
    require(std::abs(a - b) <= 1e-10 + 1e-12 * std::max(std::abs(a), std::abs(b)),
            "numeric mismatch");
}
void rejected(const Captured& c, const char* expect) {
    if (c.ok || c.what.find(expect) == std::string::npos) {
        std::cerr << "expected rejection '" << expect << "', got '" << c.what << "'\n";
        require(false, "mutation accepted");
    }
}
struct Manifest {
    std::string input_hex, authority_hex, conversion_hex;
    std::string grid = "1 1 16", materials = "1", direction = "3";
    std::string sources = "source S D surface zmin 30\n";
    std::string extra;
    std::string conditions = "file conditions conditions.json ";
    std::string area = "source_area S 1\n";
    std::string boundaries =
        "boundary xmin adiabatic\nboundary xmax adiabatic\nboundary ymin adiabatic\nboundary ymax "
        "adiabatic\nboundary zmin adiabatic\nboundary zmax convective 298.15 1000\n";
    bool end = true;
    std::string text() const {
        std::ostringstream m;
        m << "chipcae.solve-binding/1\ninput " << input_hex << "\nfile authority authority.txt "
          << authority_hex << "\nfile conversion conversion.json " << conversion_hex << "\ngrid "
          << grid << "\nmaterials " << materials << "\ndirection_count " << direction << '\n'
          << sources << area << boundaries
          << (conditions.empty() ? "" : conditions + authority_hex + "\n") << extra
          << (end ? "end\n" : "");
        return m.str();
    }
};
} // namespace

int main(int argc, char** argv) try {
    Kokkos::ScopeGuard guard;
    const auto dir = fs::temp_directory_path() / ("d3_chain_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto input = dir / "input.native", field = dir / "field.bin";
    write(input, column(surface_only));

    // (2) Surface-source readback, six-face conservation and analytic temperature.
    auto c = solve_cli(input, field, nullptr);
    if (!c.ok)
        std::cerr << c.what << '\n' << c.err;
    require(c.ok, "surface solve failed");
    require(c.err.find("readback source_id=S target_die_id=D face=zmin declared_W=30") !=
                std::string::npos,
            "missing per-source readback");
    close(value_after(c.err, "surface_declared_W="), 30);
    close(value_after(c.err, "solver_surface_W="), 30);
    close(value_after(c.err, "six_face_out_W="), 30);
    close(value_after(c.err, "zmax_out_W="), 30);
    for (const char* side : {"xmin", "xmax", "ymin", "ymax", "zmin"})
        close(value_after(c.err, std::string(side) + "_out_W="), 0);
    auto solved = load(field.c_str(), default_max_cells);
    for (std::size_t i = 0; i < 16; ++i) {
        const double z = (double(i) + .5) / 16;
        // Bottom-face flux q=30 W/m^2 through k=2 to a 1000 W/(m^2 K) film at 298.15 K.
        close(solved.temperature[i], 298.15 + 30.0 / 1000 + 30.0 / 2 * (1 - z));
    }

    // (3) Double counting is decided by source identity, not by power or footprint.
    // Internal double count: one id as both a volume and a surface source.
    write(dir / "double.native", column("1 S D 0 0 0 1 1 0.0625 30 1 S D zmin 0 0 0 1 1 0 30"));
    rejected(solve_cli(dir / "double.native", field, nullptr), "duplicate source id");
    // Real duplicate: the same surface source declared twice.
    write(dir / "double_same.native",
          column("0 2 S D zmin 0 0 0 1 1 0 30 S D zmin 0 0 0 1 1 0 30"));
    rejected(solve_cli(dir / "double_same.native", field, nullptr), "duplicate source id");
    // Independent sources with equal power, same die and overlapping footprint stay legal
    // and are both carried by the six-face outflow.
    write(dir / "both.native", column("1 V D 0 0 0 1 1 0.0625 30 1 S D zmin 0 0 0 1 1 0 30"));
    c = solve_cli(dir / "both.native", field, nullptr);
    require(c.ok, "independent equal-power sources rejected");
    close(value_after(c.err, "six_face_out_W="), 60);

    // (4) Two independent dies, 7 W and 23 W, through the real entry, solve, snapshot and
    // readback; swapping the declaration order must give the same result.
    auto two_die = [](bool swapped) {
        std::ostringstream t;
        t << "chipcae.native-input/2 2 1 8 0 0.5 1 0 1 ";
        for (int i = 0; i <= 8; ++i)
            t << std::setprecision(17) << double(i) / 8 << ' ';
        t << "scalar 1 2 2 2 ";
        for (int i = 0; i < 16; ++i)
            t << "0 ";
        t << "0 ";
        for (int i = 0; i < 16; ++i)
            t << "0 ";
        t << "explicit6 xmin adiabatic xmax adiabatic ymin adiabatic ymax adiabatic "
             "zmin adiabatic zmax convective 298.15 1000 ";
        const std::string a = "SA A zmin 0 0 0 0.5 1 0 7 ", b = "SB B zmin 0.5 0 0 1 1 0 23 ";
        const std::string da = "A 0 0 0 1 1 8 0 ", db = "B 1 0 0 2 1 8 8 ";
        t << "0 2 " << (swapped ? b + a : a + b) << "2 " << (swapped ? db + da : da + db);
        return t.str();
    };
    std::vector<Frame> snapshots;
    for (bool swapped : {false, true}) {
        const auto path = dir / (swapped ? "two_swapped.native" : "two.native");
        const auto out = dir / (swapped ? "two_swapped.field" : "two.field");
        write(path, two_die(swapped));
        c = solve_cli(path, out, nullptr);
        if (!c.ok)
            std::cerr << c.what << '\n' << c.err;
        require(c.ok, "two-die solve failed");
        for (const char* line :
             {"readback source_id=SA target_die_id=A face=zmin declared_W=7",
              "readback source_id=SB target_die_id=B face=zmin declared_W=23",
              "source_id=SA target_die_id=A kind=surface face=zmin input_W=7 injected_W=7",
              "source_id=SB target_die_id=B kind=surface face=zmin input_W=23 injected_W=23",
              "die_id=A input_W=7",
              "die_id=B input_W=23"})
            require(c.err.find(line) != std::string::npos, "missing two-die readback");
        close(value_after(c.err, "die_id=A received_W="), 7);
        close(value_after(c.err, "die_id=B received_W="), 23);
        close(value_after(c.err, "surface_declared_W="), 30);
        close(value_after(c.err, "six_face_out_W="), 30);
        auto snap = load(out.c_str(), default_max_cells);
        std::map<std::string, std::tuple<std::string, int, double>> got;
        for (const auto& s : snap.native.surfaces)
            got.emplace(s.id, std::make_tuple(s.target_die_id, s.face, s.region.watts));
        require(snap.native.volumes.empty() && got.size() == 2 &&
                    got.at("SA") == std::make_tuple(std::string("A"), 4, 7.0) &&
                    got.at("SB") == std::make_tuple(std::string("B"), 4, 23.0),
                "snapshot source identity or attribution changed");
        close(snap.power_W, 30);
        snapshots.push_back(std::move(snap));
        // A snapshot that repeats a source id must be rejected on read-back.
        std::ifstream in(out, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), {});
        text.replace(text.find("sources 2"), 9, "sources 3");
        const auto line =
            swapped ? std::string("SB B surface zmin 23\n") : std::string("SA A surface zmin 7\n");
        text.insert(text.find("end"), line);
        write(dir / "dup.field", text);
        bool refused = false;
        try {
            (void)load((dir / "dup.field").c_str(), default_max_cells);
        } catch (const std::invalid_argument& e) {
            refused = std::string(e.what()).find("duplicate source id") != std::string::npos;
        }
        require(refused, "snapshot duplicate source id accepted");
    }
    const auto& x = snapshots[0];
    const auto& y = snapshots[1];
    require(x.temperature.size() == y.temperature.size() && x.dies.size() == y.dies.size(),
            "order changed the field shape");
    for (std::size_t i = 0; i < x.temperature.size(); ++i)
        close(x.temperature[i], y.temperature[i]);
    for (const auto& [name, die] : x.dies)
        require(x.peak(die) == y.peak(y.dies.at(name)), "order changed a die hotspot");

    // (1) Authority binding: one manifest binds input, sign-off, conversion and content.
    write(dir / "authority.txt", "synthetic sign-off\n");
    write(dir / "conditions.json", "synthetic sign-off\n");
    write(dir / "conversion.json", "{\"synthetic\":true}\n");
    Manifest good;
    good.input_hex = hex(input);
    good.authority_hex = hex(dir / "authority.txt");
    good.conversion_hex = hex(dir / "conversion.json");
    const auto manifest = dir / "binding.txt";
    auto bound = [&](const Manifest& m, const fs::path& in) {
        write(manifest, m.text());
        return solve_cli(in, field, manifest.c_str());
    };
    if (argc > 1) {
        const std::string test = argv[1];
        auto m = good;
        std::string expected;
        if (test == "id") {
            m.sources = "source X D surface zmin 30\n";
            expected = "source set mismatch";
        }
        if (test == "die") {
            m.sources = "source S OTHER surface zmin 30\n";
            expected = "source mismatch target_die_id";
        }
        if (test == "face") {
            m.sources = "source S D surface zmax 30\n";
            expected = "source mismatch";
        }
        if (test == "power") {
            m.sources = "source S D surface zmin 31\n";
            expected = "source mismatch";
        }
        if (test == "area") {
            m.area = "source_area S 2\n";
            expected = "source area mismatch";
        }
        if (test == "area_ulp") {
            std::ostringstream area;
            area << std::setprecision(17) << "source_area S " << std::nextafter(1.0, 2.0) << '\n';
            m.area = area.str();
        }
        if (test == "area_tol") {
            m.area = "source_area S 1.000000001\n";
            expected = "source area mismatch";
        }
        if (test == "small_area_tol") {
            // Synthetic 24 x 24 mm footprint at the origin; no real-part coordinates.
            const double width = 0.024;
            const double area = width * width;
            write(input, column("0 1 S D zmin 0 0 0 0.024 0.024 0 30", 3, width));
            m.input_hex = hex(input);
            std::ostringstream one_ulp;
            one_ulp << std::setprecision(17) << "source_area S " << std::nextafter(area, 1.0)
                    << '\n';
            m.area = one_ulp.str();
            c = bound(m, input);
            if (!c.ok)
                std::cerr << c.what << '\n' << c.err;
            require(c.ok, "small-area 1 ULP rounding rejected");
            std::ostringstream relative_error;
            relative_error << std::setprecision(17) << "source_area S " << area * (1 + 1e-9)
                           << '\n';
            m.area = relative_error.str();
            expected = "source area mismatch";
        }
        if (test == "kind") {
            m.boundaries.replace(0, 23, "boundary xmin convective 300 2");
            expected = "boundary kind mismatch";
        }
        if (test == "h") {
            m.boundaries.replace(m.boundaries.find("1000"), 4, "999");
            expected = "boundary h mismatch";
        }
        if (test == "temperature") {
            m.boundaries.replace(m.boundaries.find("298.15"), 6, "299.15");
            expected = "boundary temperature mismatch";
        }
        if (test == "missing_face") {
            m.boundaries.erase(0, m.boundaries.find('\n') + 1);
            expected = "six boundary faces required";
        }
        if (test == "missing_area") {
            m.area.clear();
            expected = "all surface source areas required";
        }
        if (test == "missing_conditions") {
            m.conditions.clear();
            expected = "conditions file required";
        }
        if (test == "conditions_sha") {
            write(dir / "conditions.json", "changed\n");
            expected = "file sha256 mismatch";
        }
        c = bound(m, input);
        if (test == "match" || test == "area_ulp")
            require(c.ok, "matching G5 manifest rejected");
        else
            rejected(c, expected.c_str());
        fs::remove_all(dir);
        return 0;
    }
    c = bound(good, input);
    require(c.ok && c.err.find("binding=OK input_sha256=" + good.input_hex) != std::string::npos,
            "valid binding rejected");
    // Splicing another input under this sign-off must fail even with identical structure.
    // Same grid, materials, flags and sources; only the film coefficient differs.
    auto other = column(surface_only);
    other.replace(other.find("298.15 1000"), 11, "298.15 999");
    write(dir / "other.native", other);
    rejected(bound(good, dir / "other.native"), "binding: boundary h mismatch");
    auto m = good;
    m.direction = "2";
    rejected(bound(m, input), "binding: direction_count mismatch");
    m = good;
    m.materials = "2";
    rejected(bound(m, input), "binding: materials mismatch");
    m = good;
    m.grid = "1 1 15";
    rejected(bound(m, input), "binding: grid mismatch");
    m = good;
    m.sources = "source S D surface zmin 31\n";
    rejected(bound(m, input), "binding: source mismatch");
    m = good;
    m.sources = "source S D volume - 30\n";
    rejected(bound(m, input), "binding: source mismatch");
    m = good;
    m.sources = "";
    rejected(bound(m, input), "binding: source set mismatch");
    m = good;
    m.extra = "file via ../escape.txt " + good.authority_hex + "\n";
    rejected(bound(m, input), "binding: file path must stay beside the manifest");
    m = good;
    m.end = false;
    rejected(bound(m, input), "binding: missing end");
    m = good;
    m.authority_hex = std::string(64, '0');
    rejected(bound(m, input), "binding: file sha256 mismatch");
    write(manifest,
          "chipcae.solve-binding/1\ninput " + good.input_hex +
              "\nfile conversion conversion.json " + good.conversion_hex +
              "\ngrid 1 1 16\nmaterials 1\ndirection_count 3\nsource S D surface zmin "
              "30\nend\n");
    rejected(solve_cli(input, field, manifest.c_str()),
             "binding: authority and conversion files required");
    fs::remove_all(dir);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
