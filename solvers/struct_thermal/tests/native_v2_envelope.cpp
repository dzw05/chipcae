#define main struct_thermal_product_main
#include "../src/product.cpp"
#undef main

std::string bytes(const char* p) {
    std::ifstream in(p);
    return {std::istreambuf_iterator<char>(in), {}};
}
int main(int argc, char** argv) try {
    // Synthetic parameters 298.15, 1000, 30 are not signed values. RB1 IDs remain PENDING.
    Frame a;
    a.size = {1, 1, 1};
    for (auto& axis : a.axis)
        axis = {0, 1};
    a.temperature = {300};
    a.power_W = 30;
    a.dies.emplace("D", Die{{0, 0, 0}, {1, 1, 1}, 0});
    a.native.explicit6 = true;
    a.native.boundaries[5] = {"convective", 298.15, 1000};
    NativeSource s;
    s.id = "synthetic-source";
    s.target_die_id = "D";
    s.region.watts = 30;
    a.native.volumes.push_back(s);
    const std::string mode = argc > 1 ? argv[1] : "all";
    const std::string path = "envelope-" + mode + ".field";
    auto check = [&](const Frame& b, const char* expected) {
        auto disk_a = a, disk_b = b;
        if (!disk_a.native.explicit6)
            disk_a.boundary = {300, 300, 2};
        if (!disk_b.native.explicit6)
            disk_b.boundary = {300, 300, 2};
        save(disk_a, path.c_str());
        disk_a = load(path.c_str(), default_max_cells);
        save(disk_b, path.c_str());
        disk_b = load(path.c_str(), default_max_cells);
        std::ostringstream out;
        auto* old = std::cout.rdbuf(out.rdbuf());
        compare(disk_a, disk_b, "D", 1e-6, false);
        std::cout.rdbuf(old);
        require(out.str().find(expected) != std::string::npos, "wrong comparison classification");
    };
    if (mode == "xmin") {
        auto b = a;
        b.native.boundaries[0] = {"convective", 298.15, 1000};
        check(b, "BOUNDARY_CHANGED");
    } else if (mode == "power") {
        auto b = a;
        b.power_W = 31;
        b.native.volumes[0].region.watts = 31;
        check(b, "POWER_REVISION");
        b = a;
        b.native.volumes[0].target_die_id = "E";
        b.dies.clear();
        b.dies.emplace("E", Die{{0, 0, 0}, {1, 1, 1}, 0});
        require(std::string_view(revision(a, b)) == "SOURCE_SET_CHANGED", "host change");
        b = a;
        b.native.volumes[0].id = "other";
        check(b, "SOURCE_SET_CHANGED");
        b = a;
        b.native.explicit6 = false;
        check(b, "LEGACY_INSUFFICIENT");
        std::swap(a, b);
        check(b, "LEGACY_INSUFFICIENT");
    } else {
        save(a, path.c_str());
        auto original = bytes(path.c_str());
        auto b = load(path.c_str(), default_max_cells);
        save(b, path.c_str());
        require(bytes(path.c_str()) == original, "lossy explicit6 roundtrip");
        require(b.native.volumes[0].id == s.id && b.native.volumes[0].region.watts == 30,
                "source roundtrip");
        auto reject = [&](std::string text) {
            {
                std::ofstream out(path);
                out << text;
            }
            bool rejected = false;
            try {
                (void)load(path.c_str(), default_max_cells);
            } catch (const std::invalid_argument&) {
                rejected = true;
            }
            require(rejected, "accepted malformed envelope");
        };
        auto replace = [&](std::string from, std::string to) {
            auto text = original;
            text.replace(text.find(from), from.size(), to);
            reject(text);
        };
        reject(original.substr(0, original.find("end")));
        reject(original + original.substr(original.find("bc6/1")));
        reject(original + "garbage");
        reject(original.substr(0, original.find("bc6/1")));
        replace("xmin adiabatic", "xmax adiabatic");
        replace("xmin adiabatic", "xmin unknown");
        replace("xmin adiabatic", "xmin fixed 0");
        replace("xmin adiabatic", "xmin convective 300 -1");
        replace("xmin adiabatic", "xmin fixed nan");
        replace("sources 1", "sources 2");
        replace("end", "synthetic-source D volume - 0\nend");
        replace("sources 1", "sources 2\nsynthetic-source D volume - 0");
        replace(" D volume", " missing volume");
        replace("volume - 30", "volume - 29");
        replace("volume -", "volume xmin");
        auto mixed = a;
        mixed.native.boundaries[0] = {"fixed", 301.1234567890123, 0};
        mixed.native.volumes[0].region.watts = 25;
        auto surface = s;
        surface.id = "synthetic-surface";
        surface.face = 3;
        surface.region.watts = 5;
        mixed.native.surfaces.push_back(surface);
        save(mixed, path.c_str());
        auto mixed_bytes = bytes(path.c_str());
        save(load(path.c_str(), default_max_cells), path.c_str());
        require(bytes(path.c_str()) == mixed_bytes, "mixed sources/fixed face roundtrip");
        if (argc > 2) {
            const auto fixtures = std::filesystem::path(argv[2]);
            const auto expected = bytes((fixtures / "native-three-cell.expected.field").c_str());
            const char* input = mode == "legacy" ? "native-three-cell.v2.input.native"
                                                 : "native-three-cell.input.native";
            run((fixtures / input).c_str(), path.c_str(), Options{});
            require(bytes(path.c_str()) == expected, "v1/legacy baseline save bytes changed");
        }
        // Legacy field roundtrip remains byte-identical, with no optional segment.
        a.native.explicit6 = false;
        a.boundary = {300, 300, 2};
        save(a, path.c_str());
        auto legacy = bytes(path.c_str());
        save(load(path.c_str(), default_max_cells), path.c_str());
        require(bytes(path.c_str()) == legacy && legacy.find("bc6/1") == std::string::npos,
                "legacy bytes changed");
    }
    std::filesystem::remove(path);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
