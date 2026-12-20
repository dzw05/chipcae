#include "chipcae/geometry/ecad/odbpp.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace chipcae::geometry::ecad;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

struct TemporaryJob {
    fs::path root;

    TemporaryJob() {
        std::random_device random;
        do {
            root = fs::temp_directory_path() / ("odbpp-thickness-" + std::to_string(random()));
        } while (!fs::create_directory(root));
    }

    ~TemporaryJob() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }

    void write(const std::string& type,
               const std::string& attributes,
               const std::string& units = "MM") const {
        const auto put = [&](const fs::path& file, const std::string& text) {
            fs::create_directories(file.parent_path());
            std::ofstream out(file);
            out << text;
            out.close();
            require(out.good(), "cannot write " + file.string());
        };
        const std::string header = "UNITS=" + units + "\n";
        put(root / "matrix/matrix",
            header + "STEP {\nNAME=pcb\n}\nLAYER {\nROW=1\nNAME=FoIl\nTYPE=" + type + "\n}\n");
        put(root / "steps/pcb/profile",
            header + "S P 0\nOB 0 0 I\nOS 1 0\nOS 1 1\nOS 0 1\nOS 0 0\nOE\nSE\n");
        put(root / "steps/pcb/layers/foil/features", header);
        put(root / "steps/pcb/layers/foil/attrlist", attributes);
    }
};

bool same_bits(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

void check_thickness(const char* field, double actual, double reference) {
    if (std::isfinite(actual) && std::abs(actual - reference) / std::abs(reference) <= 1e-12)
        return;
    std::ostringstream message;
    message << std::setprecision(15) << field << " actual=" << actual
            << " m, expected=" << reference << " m (relative limit 1e-12)";
    throw std::runtime_error(message.str());
}

void check_model(const ImportResult& result, double expected, bool copper) {
    require(bool(result), result.error);
    require(result.model.layers.size() == 1, "expected one model layer");
    const auto& layer = result.model.layers.front();
    require(layer.name == "FoIl" && layer.copper == copper,
            "layer spelling or copper flag changed");
    check_thickness("model", layer.thickness_m, expected);
}

void check_read(const fs::path& root,
                double expected,
                bool copper,
                const OdbReadOptions& options = {},
                std::optional<double> original = {}) {
    std::vector<ThicknessRecord> records{{"stale", 1, "stale", {}}};
    const auto result = read_odbpp(root, options, &records);
    check_model(result, expected, copper);
    require(records.size() == 1 && records.front().layer == "FoIl", "expected one FoIl record");
    const auto& record = records.front();
    require(same_bits(record.thickness_m, result.model.layers.front().thickness_m),
            "record and model thickness differ");
    if (options.overrides.empty()) {
        require(record.source == "odb", "expected odb provenance");
        check_model(read_odbpp(root), expected, copper);
    } else {
        require(record.source == "override", "expected override provenance");
        require(same_bits(record.thickness_m, expected), "override bits changed");
    }
    require(record.odb_value_m.has_value() == original.has_value(),
            original ? "missing ODB conflict" : "unexpected ODB conflict");
    if (original) {
        check_thickness("odb_value_m", *record.odb_value_m, *original);
        require(same_bits(*record.odb_value_m, *original), "original thickness bits changed");
    }
}

void check_missing(const fs::path& root) {
    std::vector<ThicknessRecord> records{{"stale", 1, "stale", {}}};
    for (const auto& result : {read_odbpp(root), read_odbpp(root, {}, &records)}) {
        require(!result && result.error.find("FoIl") != std::string::npos,
                "missing thickness must reject and identify FoIl");
    }
    require(records.empty(), "failed read published records");
    check_read(root, 70e-6, true, {{{"foil", 70e-6}}});
}
} // namespace

int main() {
    TemporaryJob job;
    int passed = 0;
    int failures = 0;
    const auto run = [&](const std::string& name, auto test) {
        try {
            test();
            ++passed;
        } catch (const std::exception& error) {
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
            ++failures;
        }
    };

    const std::string coarse = ".layer_dielectric=0.03\n";
    const std::string weight = ".copper_weight=35.0\n";
    const auto odb = [&](const std::string& type,
                         const std::string& attributes,
                         double expected,
                         const std::string& units = "MM",
                         bool copper = true) {
        auto name = type + " " + units + " " + attributes;
        std::replace(name.begin(), name.end(), '\n', ' ');
        run(name, [&] {
            job.write(type, attributes, units);
            check_read(job.root, expected, copper);
        });
    };

    for (const auto* type : {"SIGNAL", "POWER_GROUND"}) {
        odb(type, coarse + weight, 35e-6);
        odb(type, weight + coarse, 35e-6);
        odb(type, ".layer_dielectric=0.01\n.copper_weight=18.0\n", 18e-6);
        odb(type, ".copper_weight=18.0\n.layer_dielectric=0.01\n", 18e-6);
    }
    odb("PoWeR_GrOuNd", coarse + ".copper_weight=35.123456789\n", 35.123456789e-6);
    odb("SIGNAL", ".layer_dielectric=1.20\n.copper_weight=1205.25\n", 1205.25e-6);
    odb("SIGNAL", coarse + ".copper_weight=0.0035125e+4\n", 35.125e-6);
    odb("SIGNAL", coarse + ".copper_weight=35125E-3\n", 35.125e-6);
    odb("SIGNAL", coarse + ".copper_weight=35e+\n", 30e-6);
    odb("SIGNAL", coarse + ".copper_weight=35e-99999999999999999999\n", 30e-6);
    // The decimal just below 40 rounds to 40 in binary64 but still truncates to 0.03 mm.
    odb("SIGNAL", coarse + ".copper_weight=39.99999999999999999999\n", 39.99999999999999999999e-6);
    odb("SIGNAL", coarse + ".copper_weight=40.0\n", 30e-6);
    odb("SIGNAL", coarse, 30e-6);
    odb("SIGNAL", ".layer_dielectric=0.001\n", 25.4e-6, "INCH");
    odb("SIGNAL", ".layer_dielectric=0.001\n" + weight, 25.4e-6, "INCH");
    odb("SIGNAL", coarse + weight, 762e-6, "INCH");
    odb("DIELECTRIC", coarse + weight, 30e-6, "MM", false);
    for (const auto* value :
         {"1.0", "nan", "inf", "35x", "", "0", "-35", "1e9999", "30.0", "29.999"})
        odb("SIGNAL", coarse + ".copper_weight=" + value + "\n", 30e-6);
    odb("SIGNAL", ".layer_dielectric=0.035\n.copper_weight=35.5\n", 35e-6);
    odb("SIGNAL", ".layer_dielectric=0.030\n" + weight, 30e-6);
    odb("SIGNAL", ".layer_dielectric=3e-2\n" + weight, 30e-6);

    // The last entry for each key determines which pair reaches the reader.
    odb("SiGnAl", ".layer_dielectric=0.01\n.copper_weight=18.0\n" + coarse + weight, 35e-6);
    odb("SIGNAL", coarse + weight + ".copper_weight=1.0\n", 30e-6);
    // Even a weight that would truncate to zero cannot supply a missing thickness.
    run("zero thickness with sub-10 micron weight", [&] {
        job.write("SIGNAL", ".layer_dielectric=0.00\n.copper_weight=5.0\n");
        check_missing(job.root);
    });
    for (const std::string field : {"",
                                    ".layer_dielectric=",
                                    ".layer_dielectric=0",
                                    ".layer_dielectric=-0.03",
                                    ".layer_dielectric=0.03x",
                                    ".layer_dielectric=nan",
                                    ".layer_dielectric=inf",
                                    ".layer_dielectric=1e9999"}) {
        run("weight with missing or invalid thickness " + field, [&] {
            job.write("SIGNAL", weight + field + "\n");
            check_missing(job.root);
        });
    }

    job.write("SIGNAL", coarse + weight);
    run("different override",
        [&] { check_read(job.root, 70e-6, true, {{{"fOiL", 70e-6}}}, 35e-6); });
    run("equal override", [&] { check_read(job.root, 35e-6, true, {{{"fOiL", 35e-6}}}); });
    run("one ULP override", [&] {
        const double adjacent = std::nextafter(35e-6, std::numeric_limits<double>::infinity());
        check_read(job.root, adjacent, true, {{{"fOiL", adjacent}}}, 35e-6);
    });
    run("duplicate folded overrides", [&] {
        std::vector<ThicknessRecord> records{{"stale", 1, "stale", {}}};
        const auto result = read_odbpp(job.root, {{{"fOiL", 35e-6}, {"foil", 70e-6}}}, &records);
        require(!result && records.empty(), "folded duplicates must reject and clear records");
    });
    run("single rounding of the recovered metre value", [&] {
        // Just above the midpoint between 35e-6 and its next binary64 neighbour.
        job.write("SIGNAL", coarse + ".copper_weight=35.000000000000000323\n");
        const double original = std::nextafter(35e-6, std::numeric_limits<double>::infinity());
        check_read(job.root, original, true);
        check_read(job.root, 35e-6, true, {{{"foil", 35e-6}}}, original);
        check_read(job.root, original, true, {{{"foil", original}}});
    });
    std::cout << passed << " passed, " << failures << " failed\n";
    return failures == 0 ? 0 : 1;
}
