#include "chipcae/io/detail/hdf5.hpp"
#include "chipcae/io/file_sha256.hpp"
#include "chipcae/io/vtkhdf_results_reader.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <spawn.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace {
namespace fs = std::filesystem;
using chipcae::Index;
using chipcae::hdf_detail::check;
using chipcae::hdf_detail::H5;
using chipcae::io::ResultsPartition;
using chipcae::io::ResultsReader;
using chipcae::io::ResultsStep;
using chipcae::io::ResultsWriter;

const std::vector<std::string> names = {"T",
                                        "U",
                                        "cell_kind",
                                        "conductivity_diag",
                                        "copper_fraction",
                                        "elem_gid",
                                        "layer_id",
                                        "material_id",
                                        "volume"};

// Throwing checks remain active under -DNDEBUG. Expectations use independent grid formulas.
void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

void near(double actual, double expected, const std::string& message) {
    require(std::abs(actual - expected) <= 1e-10 + 5.5e-6 * std::abs(expected), message);
}

template <class F>
void runtime_error_with(F&& call, const std::string& fragment) {
    try {
        call();
    } catch (const std::runtime_error& error) {
        require(std::string(error.what()).find(fragment) != std::string::npos,
                "runtime_error must contain supplied text: " + fragment + "; got: " + error.what());
        return;
    }
    throw std::runtime_error("expected runtime_error containing: " + fragment);
}

struct TemporaryDirectory {
    fs::path path;
    TemporaryDirectory() {
        std::random_device random;
        for (int attempt = 0; attempt < 100; ++attempt) {
            auto candidate = fs::temp_directory_path() / ("vtsr-" + std::to_string(random()));
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("cannot create temporary fixture directory");
    }
    ~TemporaryDirectory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

ResultsStep grid(int nx, int ny, int nz, double temperature_shift = 0) {
    ResultsStep step;
    auto& p = step.hex;
    const auto np = static_cast<std::size_t>(nx + 1) * static_cast<std::size_t>(ny + 1) *
                    static_cast<std::size_t>(nz + 1);
    const auto nc =
        static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) * static_cast<std::size_t>(nz);
    p.points.reserve(3 * np);
    p.T.reserve(np);
    p.U.reserve(3 * np);
    for (int k = 0; k <= nz; ++k)
        for (int j = 0; j <= ny; ++j)
            for (int i = 0; i <= nx; ++i) {
                const auto q = static_cast<double>(p.T.size());
                p.points.insert(p.points.end(), {double(i), double(j), double(k)});
                p.T.push_back(273.15 + q + temperature_shift);
                p.U.insert(p.U.end(), {0.001 * q, 0.002 * q, 0.003 * q});
            }
    const auto vertex = [=](int i, int j, int k) -> Index {
        return (Index(k) * (ny + 1) + j) * (nx + 1) + i;
    };
    p.hex.reserve(8 * nc);
    for (int k = 0; k < nz; ++k)
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i)
                p.hex.insert(p.hex.end(),
                             {vertex(i, j, k),
                              vertex(i + 1, j, k),
                              vertex(i + 1, j + 1, k),
                              vertex(i, j + 1, k),
                              vertex(i, j, k + 1),
                              vertex(i + 1, j, k + 1),
                              vertex(i + 1, j + 1, k + 1),
                              vertex(i, j + 1, k + 1)});
    for (std::size_t c = 0; c < nc; ++c) {
        p.layer_id.push_back(static_cast<std::int32_t>(c % 3));
        p.material_id.push_back(static_cast<std::int32_t>((c / 3) % 2));
        p.cell_kind.push_back(c % 2 == 0 ? 0 : 2); // Avoid kind 1, which requires cut geometry.
        p.elem_gid.push_back(static_cast<Index>(17 + 3 * c));
        p.volume.push_back(1);
        p.copper_fraction.push_back(0.125 * static_cast<double>(c % 9));
        const auto v = static_cast<double>(c % 7);
        p.conductivity_diag.insert(p.conductivity_diag.end(), {400 + v, 200 + v, 1 + v});
    }
    return step;
}

fs::path write_run(const fs::path& run, int n, bool t_only = false, bool two_steps = false) {
    const fs::path stack = fs::path(CHIPCAE_SOURCE_DIR) / "schema/examples/fcbga_demo.stack.json";
    const auto write = [&](ResultsWriter& writer) {
        writer.set_mesh({n, n, 0, std::int64_t(n) * n * 32, 32, std::string(64, 'a'), 0});
        writer.write_step(0, 0, grid(n, n, 32));
        const auto summaries = [&](int step, double shift) {
            writer.add_summary("warpage_pv", 0, "m", step);
            writer.add_summary(
                "T_max", 273.15 + double((n + 1) * (n + 1) * 33 - 1) + shift, "K", step);
            writer.add_summary("U_mag_max", 0, "m", step);
        };
        summaries(0, 0);
        if (two_steps) {
            writer.write_step(7, 7, grid(n, n, 32, 1000));
            summaries(7, 1000);
        }
        writer.finalize();
    };
    if (t_only) {
        ResultsWriter writer(run, stack, {}, {}, {"T"});
        write(writer);
    } else {
        ResultsWriter writer(run, stack);
        write(writer);
    }
    return run / "out/step-0.vtkhdf";
}

void check_topology(const ResultsPartition& p) {
    require(p.points.size() == 166419, "mandatory points.size() must be 166419");
    require(p.hex.size() == 409600, "mandatory hex.size() must be 409600");
    for (std::size_t q = 0; q < 55473; ++q) {
        near(p.points[3 * q], static_cast<double>(q % 41), "point x");
        near(p.points[3 * q + 1], static_cast<double>((q / 41) % 41), "point y");
        near(p.points[3 * q + 2], static_cast<double>(q / 1681), "point z");
    }
    // Eight vertices in VTK hex order, derived from cell number and point-plane stride.
    constexpr std::array<Index, 8> corner = {0, 1, 42, 41, 1681, 1682, 1723, 1722};
    for (std::size_t c = 0; c < 51200; ++c) {
        const auto base = static_cast<Index>((c / 1600) * 1681 + ((c / 40) % 40) * 41 + c % 40);
        for (std::size_t v = 0; v < corner.size(); ++v)
            require(p.hex[8 * c + v] == base + corner[v],
                    "hex vertex order at cell " + std::to_string(c));
    }
    require(p.connectivity.empty() && p.offsets.empty() && p.face_conn.empty() &&
                p.face_off.empty() && p.poly_faces.empty() && p.poly_off.empty(),
            "all cut topology members must be empty, including offsets");
}

void check_fields(const ResultsPartition& p,
                  const std::vector<std::string>& selected,
                  double shift = 0) {
    const auto has = [&](const std::string& name) {
        return std::find(selected.begin(), selected.end(), name) != selected.end();
    };
    const auto size = [&](const auto& values, const std::string& name, std::size_t count) {
        require(values.size() == (has(name) ? count : 0),
                name + ": requested size or unrequested emptiness");
    };
    size(p.T, "T", 55473);
    size(p.U, "U", 166419);
    size(p.layer_id, "layer_id", 51200);
    size(p.material_id, "material_id", 51200);
    size(p.cell_kind, "cell_kind", 51200);
    size(p.elem_gid, "elem_gid", 51200);
    size(p.volume, "volume", 51200);
    size(p.copper_fraction, "copper_fraction", 51200);
    size(p.conductivity_diag, "conductivity_diag", 153600);
    if (has("T")) {
        near(p.T[0], 273.15 + shift, "T first");
        near(p.T[100], 373.15 + shift, "T sample 100");
        near(p.T[55472], 55745.15 + shift, "T last");
        for (std::size_t q = 0; q < 55473; ++q)
            near(p.T[q], 273.15 + static_cast<double>(q) + shift, "T formula");
    }
    if (has("U")) {
        near(p.U[300], 0.1, "U[100].x");
        near(p.U[301], 0.2, "U[100].y");
        near(p.U[302], 0.3, "U[100].z");
        for (std::size_t q = 0; q < 55473; ++q)
            for (std::size_t d = 0; d < 3; ++d)
                near(p.U[3 * q + d], 0.001 * static_cast<double>((d + 1) * q), "U formula");
    }
    for (std::size_t c = 0; c < 51200; ++c) {
        if (has("layer_id"))
            require(p.layer_id[c] == static_cast<std::int32_t>(c % 3),
                    "layer_id formula {0,1,2,0,...}");
        if (has("material_id"))
            require(p.material_id[c] == static_cast<std::int32_t>((c / 3) % 2),
                    "material_id formula");
        if (has("cell_kind"))
            require(p.cell_kind[c] == (c % 2 == 0 ? 0 : 2), "cell_kind formula");
        if (has("elem_gid"))
            require(p.elem_gid[c] == static_cast<Index>(17 + 3 * c), "elem_gid formula");
        if (has("volume"))
            near(p.volume[c], 1, "volume formula");
        if (has("copper_fraction"))
            near(p.copper_fraction[c], static_cast<double>(c % 9) / 8, "copper_fraction formula");
        if (has("conductivity_diag")) {
            near(p.conductivity_diag[3 * c], 400 + static_cast<double>(c % 7), "conductivity x");
            near(
                p.conductivity_diag[3 * c + 1], 200 + static_cast<double>(c % 7), "conductivity y");
            near(p.conductivity_diag[3 * c + 2], 1 + static_cast<double>(c % 7), "conductivity z");
        }
    }
}

template <class T>
std::vector<T> reference_dataset(hid_t group, const char* name) {
    H5 dataset(H5Dopen2(group, name, H5P_DEFAULT), H5Dclose);
    H5 space(H5Dget_space(dataset), H5Sclose);
    const auto count = H5Sget_simple_extent_npoints(space);
    require(count >= 0 && static_cast<unsigned long long>(count) <=
                              std::numeric_limits<std::size_t>::max() / sizeof(T),
            "reference dataset extent");
    std::vector<T> values(static_cast<std::size_t>(count));
    if (!values.empty())
        check(H5Dread(dataset,
                      chipcae::hdf_detail::native<T>(),
                      H5S_ALL,
                      H5S_ALL,
                      H5P_DEFAULT,
                      values.data()));
    return values;
}

// U-20261205-073: the reference retains mandatory topology and every field simultaneously.
ResultsPartition reference_all(const fs::path& path) {
    H5 file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    H5 hex(H5Gopen2(file, "/VTKHDF/hex", H5P_DEFAULT), H5Gclose);
    H5 pd(H5Gopen2(hex, "PointData", H5P_DEFAULT), H5Gclose);
    H5 cd(H5Gopen2(hex, "CellData", H5P_DEFAULT), H5Gclose);
    ResultsPartition p;
    p.points = reference_dataset<double>(hex, "Points");
    p.hex = reference_dataset<Index>(hex, "Connectivity");
    p.T = reference_dataset<double>(pd, "T");
    p.U = reference_dataset<double>(pd, "U");
    p.layer_id = reference_dataset<std::int32_t>(cd, "layer_id");
    p.material_id = reference_dataset<std::int32_t>(cd, "material_id");
    p.cell_kind = reference_dataset<std::int32_t>(cd, "cell_kind");
    p.elem_gid = reference_dataset<Index>(cd, "elem_gid");
    p.volume = reference_dataset<double>(cd, "volume");
    p.copper_fraction = reference_dataset<double>(cd, "copper_fraction");
    p.conductivity_diag = reference_dataset<double>(cd, "conductivity_diag");
    return p;
}

std::int64_t rss_kib() {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage failed");
#if defined(__APPLE__)
    return static_cast<std::int64_t>(usage.ru_maxrss / 1024);
#else
    return static_cast<std::int64_t>(usage.ru_maxrss);
#endif
}

std::size_t retained_size(const ResultsPartition& p) {
    return p.points.size() + p.hex.size() + p.T.size() + p.U.size() + p.layer_id.size() +
           p.material_id.size() + p.cell_kind.size() + p.elem_gid.size() + p.volume.size() +
           p.copper_fraction.size() + p.conductivity_diag.size();
}

int rss_child(const std::string& mode, const fs::path& path) {
    const auto before = rss_kib(); // Includes ResultsReader construction in the measured interval.
    const auto p = mode == "ref" ? reference_all(path) : ResultsReader(path).read_hex({"T"});
    const auto after = rss_kib();
    std::cout << after - before << ' ' << retained_size(p) << ' ' << before << ' ' << after << '\n';
    return 0;
}

struct SpawnActions {
    posix_spawn_file_actions_t value{};
    SpawnActions() { require(posix_spawn_file_actions_init(&value) == 0, "spawn actions init"); }
    ~SpawnActions() { posix_spawn_file_actions_destroy(&value); }
};

void reap(pid_t child) {
    int status = 0;
    pid_t reaped;
    do {
        reaped = waitpid(child, &status, 0);
    } while (reaped < 0 && errno == EINTR);
    require(reaped == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
            "RSS child failed or was not reaped");
}

std::int64_t child_delta(const std::string& executable,
                         const std::string& mode,
                         int n,
                         const fs::path& path,
                         const fs::path& capture) {
    SpawnActions actions;
    require(
        posix_spawn_file_actions_addopen(
            &actions.value, STDOUT_FILENO, capture.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600) ==
            0,
        "spawn stdout capture");
    std::array<std::string, 5> arguments = {
        executable, "rss_dispatch", mode, std::to_string(n), path.string()};
    std::array<char*, 6> argv{};
    for (std::size_t i = 0; i < arguments.size(); ++i)
        argv[i] = arguments[i].data();
    pid_t child = 0;
    require(
        posix_spawn(&child, executable.c_str(), &actions.value, nullptr, argv.data(), environ) == 0,
        "posix_spawn failed");
    reap(child);
    std::ifstream input(capture);
    std::int64_t delta = -1;
    std::int64_t before = -1, after = -1;
    std::size_t retained = 0;
    require(bool(input >> delta >> retained >> before >> after) && delta >= 0 && before >= 0 &&
                after - before == delta,
            "invalid RSS child output");
    std::string extra;
    require(!(input >> extra), "unexpected RSS child output");
    std::cout << "RSS " << mode << ' ' << n << " before=" << before << " after=" << after
              << " delta=" << delta << " retained=" << retained << '\n';
    return delta;
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

double elapsed(const std::function<ResultsPartition()>& read) {
    const auto start = std::chrono::steady_clock::now();
    const auto p = read();
    const auto end = std::chrono::steady_clock::now();
    // Observable use after the clock sample keeps the returned vectors alive during the read.
    const volatile auto retained = retained_size(p);
    (void)retained;
    return std::chrono::duration<double>(end - start).count();
}

struct Checks {
    int failures = 0;
    void run(const std::string& name, const std::function<void()>& test) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    }
};

void efficiency(Checks& tests,
                const std::string& executable,
                const fs::path& small,
                const fs::path& large,
                const fs::path& capture) {
    // Warm both files before launching fresh children. Fixtures are generated only by the parent.
    require(chipcae::io::file_sha256(small).has_value() &&
                chipcae::io::file_sha256(large).has_value(),
            "warm fixture cache");
    std::array<std::int64_t, 2> slopes{};
    for (std::size_t mode = 0; mode < 2; ++mode) {
        std::array<std::int64_t, 2> minima{};
        for (std::size_t size = 0; size < 2; ++size) {
            minima[size] = std::numeric_limits<std::int64_t>::max();
            for (int repeat = 0; repeat < 3; ++repeat)
                minima[size] = std::min(minima[size],
                                        child_delta(executable,
                                                    mode == 0 ? "tonly" : "ref",
                                                    size == 0 ? 40 : 80,
                                                    size == 0 ? small : large,
                                                    capture));
        }
        slopes[mode] = minima[1] - minima[0]; // Signed slopes; do not clamp negative noise.
    }
    tests.run("M2 reference slope", [&] {
        require(slopes[1] >= 20480, "M2 slope must be >=20480 KiB; measurement invalid");
    });
    tests.run("M1 absolute slope",
              [&] { require(slopes[0] <= 16384, "M1 slope must be <=16384 KiB"); });
    tests.run("M1 relative slope", [&] {
        require(static_cast<double>(slopes[0]) <= 0.70 * static_cast<double>(slopes[1]),
                "M1 slope must be <=0.70*M2");
    });

    std::vector<double> ref_times, new_times;
    // Warm the HDF5 paths, then alternate reference/new, three samples each (five if very short).
    (void)reference_all(large);
    (void)ResultsReader(large).read_hex({"T"});
    const auto sample = [&] {
        ref_times.push_back(elapsed([&] { return reference_all(large); }));
        new_times.push_back(elapsed([&] { return ResultsReader(large).read_hex({"T"}); }));
    };
    for (int repeat = 0; repeat < 3; ++repeat)
        sample();
    if (median(ref_times) < 0.002 && median(new_times) < 0.002)
        for (int repeat = 0; repeat < 2; ++repeat)
            sample();
    const auto t_ref = median(ref_times), t_new = median(new_times);
    std::cout << std::setprecision(12) << "{\"m1_slope_kib\":" << slopes[0]
              << ",\"m2_slope_kib\":" << slopes[1] << ",\"t_ref_s\":" << t_ref
              << ",\"t_new_s\":" << t_new << "}\n";
    tests.run("T1 median",
              [&] { require(t_new <= t_ref, "T1 median(new) must be <=median(ref)"); });
}

fs::path
variant(const fs::path& source, const std::string& suffix, const std::function<void(hid_t)>& edit) {
    auto path = source.parent_path() / (suffix + ".vtkhdf");
    fs::copy_file(source, path);
    H5 file(H5Fopen(path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT), H5Fclose);
    edit(file);
    return path;
}

void correctness(Checks& tests,
                 const fs::path& path,
                 const fs::path& t_only,
                 const fs::path& second) {
    const auto before = chipcae::io::file_sha256(path);
    require(before.has_value(), "initial SHA-256 must succeed");
    tests.run("field_names exact stable order", [&] {
        const ResultsReader reader(path);
        require(reader.field_names() == names,
                "field_names must enumerate PointData then CellData in unsigned-byte order");
        require(reader.field_names() == names, "field_names repeat must remain stable");
    });
    std::vector<std::vector<std::string>> selections = {
        {"T"}, {"U", "layer_id"}, {}, names, {"T", "T", "layer_id", "layer_id"}};
    for (const auto& name : names)
        selections.push_back({name});
    for (std::size_t i = 0; i < selections.size(); ++i) {
        tests.run("subset formulas " + std::to_string(i), [&, i] {
            const auto p = ResultsReader(path).read_hex(selections[i]);
            check_topology(p);
            check_fields(p, selections[i]);
        });
    }
    tests.run("missing requested field", [&] {
        const ResultsReader reader(path);
        runtime_error_with([&] { (void)reader.read_hex({"T", "no_such_field"}); }, "no_such_field");
        runtime_error_with([&] { (void)reader.read_hex({"no_such_field", "T"}); }, "no_such_field");
    });
    tests.run("T-selected writer file", [&] {
        const ResultsReader reader(t_only);
        const auto actual = reader.field_names();
        require(std::find(actual.begin(), actual.end(), "T") != actual.end(),
                "T-selected file contains T");
        require(std::find(actual.begin(), actual.end(), "U") == actual.end(),
                "T-selected file excludes U");
        const auto p = reader.read_hex({"T"});
        check_topology(p);
        check_fields(p, {"T"});
    });
    tests.run("absent U in T-selected file", [&] {
        runtime_error_with([&] { (void)ResultsReader(t_only).read_hex({"U"}); }, "U");
    });
    tests.run("distinct steps", [&] {
        const ResultsReader first_reader(path), second_reader(second);
        check_fields(second_reader.read_hex({"T"}), {"T"}, 1000);
        check_fields(first_reader.read_hex({"T"}), {"T"});
    });
    tests.run("empty sibling blocks", [&] {
        const auto empty = variant(path, "empty-siblings", [&](hid_t file) {
            for (const auto* name : {"cut", "eb_surface", "particles"}) {
                const auto group = std::string("/VTKHDF/") + name;
                check(H5Ldelete(file, group.c_str(), H5P_DEFAULT));
                H5 fresh(H5Gcreate2(file, group.c_str(), H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT),
                         H5Gclose);
            }
        });
        const auto p = ResultsReader(empty).read_hex({"T"});
        check_topology(p);
        check_fields(p, {"T"});
    });
    tests.run("enumerate actual datasets and unsigned bytes", [&] {
        const std::string high(1, static_cast<char>(0xc3));
        const auto extra = variant(path, "extra-fields", [&](hid_t file) {
            H5 pd(H5Gopen2(file, "/VTKHDF/hex/PointData", H5P_DEFAULT), H5Gclose);
            H5 cd(H5Gopen2(file, "/VTKHDF/hex/CellData", H5P_DEFAULT), H5Gclose);
            check(H5Lmove(pd, "T", pd, "z", H5P_DEFAULT, H5P_DEFAULT));
            check(H5Lmove(pd, "U", pd, high.c_str(), H5P_DEFAULT, H5P_DEFAULT));
            check(H5Lmove(cd, "volume", cd, "A", H5P_DEFAULT, H5P_DEFAULT));
            H5 child(H5Gcreate2(pd, "not_a_dataset", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT),
                     H5Gclose);
        });
        const std::vector<std::string> expected = {"z",
                                                   high,
                                                   "A",
                                                   "cell_kind",
                                                   "conductivity_diag",
                                                   "copper_fraction",
                                                   "elem_gid",
                                                   "layer_id",
                                                   "material_id"};
        require(ResultsReader(extra).field_names() == expected,
                "enumerate datasets, exclude groups, unsigned-byte sorting");
    });
    tests.run("unrequested datasets are never read", [&] {
        const auto unrelated = variant(path, "unrelated-fields", [&](hid_t file) {
            H5 pd(H5Gopen2(file, "/VTKHDF/hex/PointData", H5P_DEFAULT), H5Gclose);
            check(H5Ldelete(pd, "U", H5P_DEFAULT));
            const hsize_t dims[] = {55473, 2};
            H5 space(H5Screate_simple(2, dims, nullptr), H5Sclose);
            H5 malformed(
                H5Dcreate2(
                    pd, "U", H5T_NATIVE_DOUBLE, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT),
                H5Dclose);
            check(H5Lcreate_hard(pd, "T", pd, "future_field", H5P_DEFAULT, H5P_DEFAULT));
        });
        const ResultsReader reader(unrelated);
        const auto actual = reader.field_names();
        require(std::find(actual.begin(), actual.end(), "future_field") != actual.end(),
                "enumerate future datasets without assuming a ResultsPartition member");
        const auto p = reader.read_hex({"T", "T"});
        check_topology(p);
        check_fields(p, {"T"});
        check_fields(reader.read_hex({}), {});
        runtime_error_with([&] { (void)reader.read_hex({"U"}); }, "U");
        runtime_error_with([&] { (void)reader.read_hex({"future_field"}); }, "future_field");
    });
    tests.run("no HDF5 file/group/dataset leaks", [&] {
        const auto count = [] { return H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL); };
        const auto baseline = count();
        require(baseline >= 0, "HDF5 object count");
        for (int repeat = 0; repeat < 20; ++repeat) {
            {
                const ResultsReader reader(path);
                require(reader.field_names() == names, "repeated names");
                check_fields(reader.read_hex({"T"}), {"T"});
                runtime_error_with([&] { (void)reader.read_hex({"no_such_field"}); },
                                   "no_such_field");
                check_fields(reader.read_hex({"U"}), {"U"});
            }
            require(count() == baseline,
                    "HDF5 open objects must return to baseline after success/error");
        }
    });
    tests.run("SHA-256 read-only", [&] {
        const auto after = chipcae::io::file_sha256(path);
        require(after.has_value() && after->hex == before->hex && after->bytes == before->bytes,
                "all reads must preserve successful file_sha256 digest and byte count");
    });
}

void boundaries(Checks& tests, const fs::path& path, const fs::path& root) {
    const auto empty = root / "empty.vtkhdf";
    {
        std::ofstream output(empty);
    }
    std::vector<fs::path> invalid = {
        root, path.parent_path().parent_path(), root / "missing.vtkhdf", empty};
    invalid.push_back(variant(path, "wrong-root", [](hid_t file) {
        check(H5Lmove(file, "/VTKHDF", file, "/WrongRoot", H5P_DEFAULT, H5P_DEFAULT));
    }));
    invalid.push_back(variant(path, "missing-hex", [](hid_t file) {
        check(H5Ldelete(file, "/VTKHDF/hex", H5P_DEFAULT));
    }));
    invalid.push_back(variant(path, "wrong-type", [](hid_t file) {
        H5 group(H5Gopen2(file, "/VTKHDF", H5P_DEFAULT), H5Gclose);
        H5 attr(H5Aopen(group, "Type", H5P_DEFAULT), H5Aclose);
        H5 type(H5Aget_type(attr), H5Tclose);
        std::vector<char> value(H5Tget_size(type), '\0');
        value[0] = 'x';
        check(H5Awrite(attr, type, value.data()));
    }));
    // A different VTKHDF version cannot safely inherit the fixed ResultsWriter field mapping.
    struct BadVersion {
        const char* name;
        std::vector<hsize_t> dims;
        std::array<int, 3> value;
        bool floating = false;
    };
    const std::vector<BadVersion> versions = {{"older-major", {2}, {1, 8}},
                                              {"newer-major", {2}, {3, 8}},
                                              {"older-minor", {2}, {2, 7}},
                                              {"newer-minor", {2}, {2, 9}},
                                              {"scalar", {}, {2}},
                                              {"rank-two", {1, 2}, {2, 8}},
                                              {"short", {1}, {2}},
                                              {"long", {3}, {2, 8, 0}},
                                              {"non-integer", {2}, {2, 8}, true},
                                              {"missing", {}, {}}};
    for (const auto* group_path : {"/VTKHDF", "/VTKHDF/hex"}) {
        for (const auto& version : versions) {
            tests.run(std::string("unsupported Version ") + group_path + " " + version.name, [&] {
                const auto malformed = variant(
                    path,
                    std::string(group_path == std::string("/VTKHDF") ? "root-" : "hex-") +
                        version.name,
                    [&](hid_t file) {
                        H5 group(H5Gopen2(file, group_path, H5P_DEFAULT), H5Gclose);
                        check(H5Adelete(group, "Version"));
                        if (std::string(version.name) == "missing")
                            return;
                        H5 space(version.dims.empty()
                                     ? H5Screate(H5S_SCALAR)
                                     : H5Screate_simple(static_cast<int>(version.dims.size()),
                                                        version.dims.data(),
                                                        nullptr),
                                 H5Sclose);
                        H5 attr(H5Acreate2(group,
                                           "Version",
                                           version.floating ? H5T_NATIVE_DOUBLE : H5T_NATIVE_INT,
                                           space,
                                           H5P_DEFAULT,
                                           H5P_DEFAULT),
                                H5Aclose);
                        check(H5Awrite(attr, H5T_NATIVE_INT, version.value.data()));
                    });
                const auto baseline = H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL);
                runtime_error_with([&] { ResultsReader reader(malformed); }, "Version");
                runtime_error_with([&] { ResultsReader reader(malformed); }, malformed.string());
                require(H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL) == baseline,
                        "unsupported Version failure leaks HDF5 handles");
            });
        }
    }
    // Reject malformed shapes before allocating or reading; these variants start from writer
    // output.
    struct BadShape {
        const char* dataset;
        std::vector<hsize_t> dims;
        const char* request;
    };
    const std::vector<BadShape> shapes = {{"Points", {166419}, "T"},
                                          {"Points", {55473, 2}, "T"},
                                          {"Connectivity", {51200, 8}, "T"},
                                          {"Connectivity", {7}, "T"},
                                          {"PointData/T", {55472}, "T"},
                                          {"PointData/U", {55473, 2}, "U"},
                                          {"CellData/volume", {}, "volume"}};
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        const auto& shape = shapes[i];
        tests.run("malformed shape " + std::to_string(i), [&] {
            const auto malformed = variant(path, "shape-" + std::to_string(i), [&](hid_t file) {
                H5 hex(H5Gopen2(file, "/VTKHDF/hex", H5P_DEFAULT), H5Gclose);
                check(H5Ldelete(hex, shape.dataset, H5P_DEFAULT));
                H5 space(shape.dims.empty() ? H5Screate(H5S_SCALAR)
                                            : H5Screate_simple(static_cast<int>(shape.dims.size()),
                                                               shape.dims.data(),
                                                               nullptr),
                         H5Sclose);
                H5 data(H5Dcreate2(hex,
                                   shape.dataset,
                                   H5T_NATIVE_DOUBLE,
                                   space,
                                   H5P_DEFAULT,
                                   H5P_DEFAULT,
                                   H5P_DEFAULT),
                        H5Dclose);
            });
            const auto baseline = H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL);
            runtime_error_with([&] { (void)ResultsReader(malformed).read_hex({shape.request}); },
                               shape.dataset);
            require(H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL) == baseline,
                    "malformed dataset failure leaks HDF5 handles");
        });
    }
    for (const auto& bad : invalid)
        tests.run("invalid path " + bad.filename().string(), [&] {
            const auto baseline = H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL);
            for (int repeat = 0; repeat < 3; ++repeat) {
                runtime_error_with([&] { ResultsReader reader(bad); }, bad.string());
                require(H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL) == baseline,
                        "constructor failure leaks HDF5 handles");
            }
        });
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 5 && std::string(argv[1]) == "rss_dispatch") {
            // A second spawn isolates the sample from fixture generation's inherited RSS peak.
            // This process has a fresh address space and never generates or reads a fixture.
            std::string child_mode = "rss_child";
            argv[1] = child_mode.data();
            pid_t child = 0;
            require(posix_spawn(&child, argv[0], nullptr, nullptr, argv, environ) == 0,
                    "RSS dispatch spawn failed");
            reap(child);
            return 0;
        }
        chipcae::hdf_detail::ErrorSilencer silence;
        if (argc == 5 && std::string(argv[1]) == "rss_child") {
            const std::string mode(argv[2]);
            require(mode == "ref" || mode == "tonly", "unknown RSS mode");
            require(std::string(argv[3]) == "40" || std::string(argv[3]) == "80",
                    "unknown RSS grid size");
            return rss_child(mode, argv[4]);
        }
        require(argc == 1, "unexpected arguments");
        TemporaryDirectory temporary;
        const auto small = write_run(temporary.path / "small", 40, false, true);
        const auto large = write_run(temporary.path / "large", 80);
        const auto t_only = write_run(temporary.path / "t-only", 40, true);
        Checks tests;
        // Verify writer-generated reference arrays against formulas before benchmarking them.
        tests.run("reference fixture formulas", [&] { check_fields(reference_all(small), names); });
        correctness(tests, small, t_only, small.parent_path() / "step-7.vtkhdf");
        boundaries(tests, small, temporary.path);
        tests.run("efficiency harness",
                  [&] { efficiency(tests, argv[0], small, large, temporary.path / "rss.txt"); });
        require(tests.failures == 0, std::to_string(tests.failures) + " acceptance checks failed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "vtsr_subset_read: " << error.what() << '\n';
        return 1;
    }
}
