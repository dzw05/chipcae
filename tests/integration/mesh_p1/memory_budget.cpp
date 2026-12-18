#include "chipcae/mesh/background/memory_budget.hpp"

#include "support.hpp"

#ifdef CHIPCAE_TEST_JSONCONS
#include "chipcae/solve/case_loader.hpp"

#include <jsoncons/json.hpp>
#endif
#ifdef CHIPCAE_ENABLE_MPI
#include <mpi.h>
#endif

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <sys/wait.h>

namespace {
using chipcae::Index;
using namespace chipcae::mesh;
using k1::expect;
namespace fs = std::filesystem;
constexpr std::uint64_t gib8 = 8589934592ULL;
constexpr const char* memory_env = "CHIPCAE_AVAILABLE_MEMORY_BYTES";

class MemoryEnvironment {
    std::optional<std::string> original_;

public:
    MemoryEnvironment() {
        if (const auto* value = std::getenv(memory_env))
            original_ = value;
    }
    ~MemoryEnvironment() {
        if (original_)
            (void)setenv(memory_env, original_->c_str(), 1);
        else
            (void)unsetenv(memory_env);
    }
    void set(const char* value) {
        expect(setenv(memory_env, value, 1) == 0, "set memory override");
    }
};

template <class F>
int check(const std::string& name, F action) {
    try {
        action();
        std::cout << "PASS " << name << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        return 1;
    }
}

Index derived_value(const Expected<Index>& result) {
    expect(static_cast<bool>(result), "derive_cell_budget succeeds for a valid model");
    return result.value();
}

void resolved_value(const Expected<ResolvedCellBudget>& result,
                    Index value,
                    const std::string& source,
                    std::optional<std::uint64_t> available) {
    expect(static_cast<bool>(result), "resolve_cell_budget succeeds");
    expect(result.value().value == value, "resolved budget matches expected integer");
    expect(result.value().source == source, "resolved source matches exactly");
    expect(result.value().available_bytes == available, "resolved available bytes match exactly");
}

// Independent oracle: coefficients remain empirical; fixed-model tests below
// separately pin the arithmetic, so resolver and derive cannot agree by accident.
Index default_expected() {
    const auto& model = default_memory_budget_model();
    expect(std::isfinite(model.base_bytes) && model.base_bytes >= 0, "finite nonnegative base");
    expect(std::isfinite(model.bytes_per_cell) && model.bytes_per_cell > 0,
           "finite positive bytes per cell");
    expect(std::isfinite(model.safety) && model.safety > 0 && model.safety <= 0.8,
           "default safety in (0, 0.8]");
    expect(model.floor == 50000, "default model retains library floor");
    const auto raw =
        (static_cast<long double>(model.safety) * gib8 - model.base_bytes) / model.bytes_per_cell;
    if (raw <= model.floor)
        return model.floor;
    if (raw >= static_cast<long double>(std::numeric_limits<Index>::max()))
        return std::numeric_limits<Index>::max();
    return static_cast<Index>(std::floor(raw));
}

int unit_tests() {
    MemoryEnvironment env;
    const MemoryBudgetModel model{200.0 * 1024 * 1024, 20.0 * 1024, 0.5};
    int failures = 0;
    failures += check("8 GiB derives 199475 cells", [&] {
        expect(derived_value(derive_cell_budget(gib8, model)) == 199475,
               "expected 199475, not the old 50000 floor");
    });
    failures += check("256 MiB keeps floor", [&] {
        expect(derived_value(derive_cell_budget(256ULL * 1024 * 1024, model)) == 50000,
               "256 MiB derives floor 50000");
    });
    failures += check("zero and tiny detected memory keep floor", [&] {
        for (const auto bytes : {0ULL, 1ULL, 400ULL * 1024 * 1024})
            expect(derived_value(derive_cell_budget(bytes, model)) == 50000,
                   "safety times available at or below base returns floor");
    });
    failures += check("fractional cells round down with a custom floor", [&] {
        expect(derived_value(derive_cell_budget(599, {100, 10, 0.5, 7})) == 19,
               "floor((299.5 - 100) / 10) is 19");
        expect(derived_value(derive_cell_budget(1, {100, 10, 0.5, 7})) == 7,
               "custom floor is honored");
    });
    failures += check("uint64 maximum clamps to Index maximum", [&] {
        expect(derived_value(derive_cell_budget(std::numeric_limits<std::uint64_t>::max(),
                                                {0, 0.25, 1})) == std::numeric_limits<Index>::max(),
               "derived count saturates without overflow");
    });
    failures += check("reject undefined model arithmetic", [&] {
        for (const auto& invalid :
             {MemoryBudgetModel{0, 0, 1},
              MemoryBudgetModel{0, -1, 1},
              MemoryBudgetModel{0, 10, 0},
              MemoryBudgetModel{0, 10, 1.1},
              MemoryBudgetModel{0, std::numeric_limits<double>::infinity(), 1},
              MemoryBudgetModel{std::numeric_limits<double>::quiet_NaN(), 10, 1}}) {
            const auto result = derive_cell_budget(gib8, invalid);
            expect(!result && result.error().path == "cell_budget", "malformed model rejected");
        }
    });
    env.set("8589934592");
    failures += check("explicit budget 123 wins", [&] {
        resolved_value(resolve_cell_budget(123, false), 123, "explicit", std::nullopt);
        resolved_value(resolve_cell_budget(123, true), 123, "explicit", std::nullopt);
    });
    failures += check("thickness levels use machine independent floor", [&] {
        resolved_value(resolve_cell_budget(std::nullopt, true), 50000, "floor", std::nullopt);
    });
    failures += check("environment overrides available memory exactly", [&] {
        expect(available_memory_bytes() == std::optional<std::uint64_t>{gib8},
               "available_memory_bytes reads override before OS probes");
    });
    failures += check("environment derives budget and records provenance", [&] {
        const auto expected = default_expected();
        expect(derived_value(derive_cell_budget(gib8, default_memory_budget_model())) == expected,
               "default derivation matches independent arithmetic");
        resolved_value(resolve_cell_budget(std::nullopt, false), expected, "derived", gib8);
    });
    for (const char* invalid : {"abc",
                                "",
                                "0",
                                "-1",
                                " 8589934592",
                                "8589934592 ",
                                "+8589934592",
                                "1\n",
                                "18446744073709551616"}) {
        env.set(invalid);
        failures += check(std::string("reject invalid environment [") + invalid + "]", [&] {
            const auto result = resolve_cell_budget(std::nullopt, false);
            expect(!result, "invalid environment must return an error");
            expect(!available_memory_bytes(), "invalid override never falls through to OS probe");
            expect(result.error().path == "cell_budget", "exact cell_budget error path");
            expect(result.error().reason == "invalid CHIPCAE_AVAILABLE_MEMORY_BYTES",
                   "exact invalid environment reason");
        });
        failures +=
            check(std::string("explicit bypasses invalid environment [") + invalid + "]", [&] {
                resolved_value(resolve_cell_budget(123, false), 123, "explicit", std::nullopt);
                resolved_value(resolve_cell_budget(123, true), 123, "explicit", std::nullopt);
            });
        failures +=
            check(std::string("thickness bypasses invalid environment [") + invalid + "]", [&] {
                resolved_value(
                    resolve_cell_budget(std::nullopt, true), 50000, "floor", std::nullopt);
            });
    }
    env.set("1");
    failures += check("successful tiny probe remains derived", [&] {
        resolved_value(resolve_cell_budget(std::nullopt, false),
                       default_memory_budget_model().floor,
                       "derived",
                       1);
    });
    env.set("18446744073709551615");
    failures += check("uint64 maximum is valid environment input", [&] {
        expect(available_memory_bytes() ==
                   std::optional<std::uint64_t>{std::numeric_limits<std::uint64_t>::max()},
               "maximum uint64 byte count parses exactly");
        const auto result = resolve_cell_budget(std::nullopt, false);
        expect(static_cast<bool>(result), "maximum uint64 override accepted");
        expect(result.value().source == "derived", "maximum override retains derived source");
        expect(result.value().available_bytes == std::numeric_limits<std::uint64_t>::max(),
               "maximum override retained without narrowing");
    });
    return failures == 0 ? 0 : 1;
}

#ifdef CHIPCAE_TEST_JSONCONS
class TemporaryDirectory {
public:
    fs::path path = fs::temp_directory_path() /
                    ("chipcae-memory-budget-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TemporaryDirectory() { fs::create_directories(path); }
    ~TemporaryDirectory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

std::string read_file(const fs::path& path) {
    std::ifstream input(path);
    expect(static_cast<bool>(input), "test input/output file exists");
    return {std::istreambuf_iterator<char>(input), {}};
}

void write_file(const fs::path& path, const std::string& text) {
    std::ofstream output(path);
    output << text;
    expect(static_cast<bool>(output), "write synthetic fixture");
}

void write_stack(const fs::path& directory) {
    // Read the frozen import fixture; simplify only its temporary in-memory copy.
    auto stack = jsoncons::json::parse(read_file(
        fs::path(K1_ROOT) / "tests/integration/import_cli/golden/board_2layer/stack.json"));
    stack.erase("external_refs");
    stack["outline"] = jsoncons::json::parse(R"({"box":[0,0,1,1]})");
    stack["layers"] = jsoncons::json::parse(R"([
        {"name":"core","kind":"Explicit","material":"solid","thickness":0.1,
         "n_elem_min":2,"grading":1}])");
    write_file(directory / "stack.json", stack.to_string());
}

std::string quote(const std::string& value) {
    std::string out = "'";
    for (const auto c : value)
        out += c == '\'' ? "'\\''" : std::string(1, c);
    return out + "'";
}

int preview_tests(const std::string& executable) {
    MemoryEnvironment env;
    env.set("8589934592");
    TemporaryDirectory dir;
    write_stack(dir.path);
    // 160 * 160 * 2 = 51200, with xy=25600 below the old budget so rejection
    // specifically exercises the frozen xyz reason rather than the xy guard.
    auto invoke =
        [&](const std::string& name, const std::string& extra, int expected_code, int n = 160) {
            const auto command =
                quote(executable) + " " + quote((dir.path / "stack.json").string()) + " --nx " +
                std::to_string(n) + " --ny " + std::to_string(n) +
                " --levels 1 --max-ratio 10 -o " + quote((dir.path / name).string()) + extra +
                " >" + quote((dir.path / "stdout").string()) + " 2>" +
                quote((dir.path / "stderr").string());
            const auto status = std::system(command.c_str());
            const auto diagnostic = read_file(dir.path / "stderr");
            if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != expected_code)
                throw std::runtime_error("expected preview exit " + std::to_string(expected_code) +
                                         ", actual wait status " + std::to_string(status) +
                                         "\nstderr:\n" + diagnostic);
            return diagnostic;
        };
    int failures = 0;
    failures += check("synthetic 51200-cell stack succeeds with explicit control budget",
                      [&] { (void)invoke("control", " --cell-budget 200000", 0); });
    failures += check("explicit 50000 rejects identical stack with xyz reason", [&] {
        const auto diagnostic = invoke("explicit-floor", " --cell-budget 50000", 14);
        expect(diagnostic.find("cell_budget") != std::string::npos, "cell_budget error path");
        expect(diagnostic.find("requested xyz resolution exceeds budget") != std::string::npos,
               "exact frozen xyz rejection reason");
        expect(
            diagnostic.find("cell_budget: value=50000 source=explicit available_bytes=unknown\n") !=
                std::string::npos,
            "rejected mesh retains the resolved budget for diagnosis");
    });
    failures += check("default derived budget admits identical stack and logs provenance", [&] {
        const auto expected = default_expected();
        expect(expected >= 51200, "synthetic dense count lies within derived budget");
        const auto diagnostic = invoke("derived", "", 0);
        const auto line = "cell_budget: value=" + std::to_string(expected) +
                          " source=derived available_bytes=8589934592";
        const auto pos = diagnostic.find(line);
        expect(pos != std::string::npos, "stderr contains exact derived budget provenance");
        expect(diagnostic.find("cell_budget: value=", pos + line.size()) == std::string::npos,
               "exactly one budget log line");
    });
    env.set("abc");
    failures += check("preview reports invalid override with original input error code", [&] {
        const auto diagnostic = invoke("invalid", "", 14);
        expect(diagnostic == "cell_budget: invalid CHIPCAE_AVAILABLE_MEMORY_BYTES\n",
               "invalid environment rejection text");
    });
    failures += check("explicit preview bypasses invalid override", [&] {
        const auto diagnostic = invoke("bypass", " --cell-budget 51200", 0);
        expect(
            diagnostic.find("cell_budget: value=51200 source=explicit available_bytes=unknown\n") !=
                std::string::npos,
            "explicit budget provenance");
    });
    failures += check("thickness preview bypasses invalid override and explains fixed base", [&] {
        const auto diagnostic = invoke("thickness", " --thickness-levels 1", 0, 4);
        expect(diagnostic.find("cell_budget: value=50000 source=floor available_bytes=unknown\n") !=
                   std::string::npos,
               "machine-independent budget provenance");
        expect(diagnostic.find("thickness-levels: fixed base budget") != std::string::npos,
               "fixed thickness budget reason");
    });
    failures += check("preview preserves duplicate option rejection", [&] {
        const auto diagnostic = invoke("duplicate", " --cell-budget 51200 --cell-budget 1", 1);
        expect(diagnostic == "duplicate option: --cell-budget\n",
               "duplicate rejected before probe");
    });
    return failures == 0 ? 0 : 1;
}

#ifdef CHIPCAE_ENABLE_MPI
void write_solver_inputs(const fs::path& directory, int ranks) {
    write_stack(directory);
    write_file(directory / "materials.json", R"({"schema":"chipcae.material_library/1",
        "materials":[{"id":"solid","schema_version":"1","unit_system":"SI",
        "model":"thermo_elastic","density":2000,"conductivity":2,
        "elastic":{"symmetry":"isotropic","table":{"temperatures":[300],
          "columns":{"E":[25000000000],"nu":[0.3]},
          "interpolation":"constant","extrapolation":"clamp"}},
        "thermal_expansion":{"symmetry":"isotropic","cte_type":"tangent",
          "stress_free_temperature":300,"table":{"temperatures":[300],
          "columns":{"alpha":[0.00001]},"interpolation":"constant","extrapolation":"clamp"}},
        "provenance":{"source_type":"illustrative","confidence":"illustrative"}}]})");
    write_file(directory / "case.json", R"({"schema":"chipcae.case/1.0",
        "stack":{"ref":"stack.json"},"materials":{"ref":"materials.json"},
        "mesh":{"type":"aligned_cartesian_cut","nx":2,"ny":2,"levels":1,
          "min_elems_per_layer":1,"max_ratio":10},
        "physics":[{"id":"thermal","solver":"fvm.conduction","mode":"steady"}],
        "loads":[{"type":"fixed_temperature","target":"face:zmin","T":300}],
        "solver":{"linear":{"preconditioner":"jacobi","rtol":1e-12}},
        "output":{"format":"vtkhdf","fields":["T"]}})");
    write_file(directory / "profile.json",
               "{\"schema\":\"chipcae.run_profile/1.0\",\"backend\":\"cpu\",\"gpus\":0,\"ranks\":" +
                   std::to_string(ranks) + "}");
}

int mpi_tests(int argc, char** argv, bool invalid_root) {
    MPI_Init(&argc, &argv);
    int rank = 0, ranks = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &ranks);
    MemoryEnvironment env;
    // Opposite inputs expose both independent-rank parsing and missing error broadcasts.
    env.set((rank == 0) == invalid_root ? "abc" : "8589934592");
    const auto failures = check(
        invalid_root ? "rank 0 invalid override broadcasts error 14"
                     : "rank 0 alone resolves and broadcasts budget",
        [&] {
            expect(ranks == 2, "acceptance test requires exactly two ranks");
            TemporaryDirectory dir;
            write_solver_inputs(dir.path, ranks);
            int code = 0;
            Index budget = -1;
            std::string message;
            try {
                const auto inputs = chipcae::solve::load_inputs(
                    dir.path / "case.json", dir.path / "profile.json", ranks);
                budget = inputs.grid.cell_budget;
            } catch (const chipcae::solve::InputError& error) {
                code = error.code;
                message = error.what();
            } catch (const std::exception& error) {
                code = -1;
                message = error.what();
            }
            std::array<int, 2> codes{};
            std::array<Index, 2> budgets{};
            MPI_Allgather(&code, 1, MPI_INT, codes.data(), 1, MPI_INT, MPI_COMM_WORLD);
            MPI_Allgather(&budget, 1, MPI_INT64_T, budgets.data(), 1, MPI_INT64_T, MPI_COMM_WORLD);
            int length = static_cast<int>(message.size());
            MPI_Bcast(&length, 1, MPI_INT, 0, MPI_COMM_WORLD);
            std::string root_message(static_cast<std::size_t>(length), '\0');
            if (rank == 0)
                root_message = message;
            MPI_Bcast(root_message.data(), length, MPI_CHAR, 0, MPI_COMM_WORLD);
            expect(codes[0] == codes[1], "both ranks return the same status");
            expect(message == root_message, "both ranks return identical error text");
            if (invalid_root) {
                expect(code == 14, "rank 0 invalid override rejects on every rank with code 14");
                expect(message.find("cell_budget") != std::string::npos &&
                           message.find("invalid CHIPCAE_AVAILABLE_MEMORY_BYTES") !=
                               std::string::npos,
                       "all ranks receive the cell_budget error reason");
            } else {
                if (code != 0)
                    throw std::runtime_error("valid rank 0 override must load: " + message);
                expect(budgets[0] == budgets[1], "both ranks return the same budget");
                expect(budget == default_expected(),
                       "load_inputs must use rank 0 derived budget on both ranks");
            }
        });
    int total_failures = 0;
    MPI_Allreduce(&failures, &total_failures, 1, MPI_INT, MPI_SUM, MPI_COMM_WORLD);
    MPI_Finalize();
    return total_failures == 0 ? 0 : 1;
}
#endif
#endif
} // namespace

int main(int argc, char** argv) {
    if (argc == 1)
        return unit_tests();
    const std::string mode = argv[1];
    if (mode == "mpi" || mode == "mpi-invalid") {
#if defined(CHIPCAE_ENABLE_MPI) && defined(CHIPCAE_TEST_JSONCONS)
        return mpi_tests(argc, argv, mode == "mpi-invalid");
#else
        std::cout << "SKIP: MPI load_inputs acceptance requires MPI and JSON support\n";
        return 77;
#endif
    }
#ifdef CHIPCAE_TEST_JSONCONS
    if (mode == "preview" && argc == 3)
        return preview_tests(argv[2]);
#endif
    std::cerr << "invalid memory budget test arguments\n";
    return 1;
}
