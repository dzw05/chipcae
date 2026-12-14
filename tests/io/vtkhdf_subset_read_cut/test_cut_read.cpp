#include "chipcae/io/detail/hdf5.hpp"
#include "chipcae/io/file_sha256.hpp"
#include "chipcae/io/vtkhdf_results_reader.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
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
    require(std::abs(actual - expected) <= 1e-15, message);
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
            auto candidate = fs::temp_directory_path() / ("vtsc-" + std::to_string(random()));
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

// Catch transposed point components, renumbered topology and accidental hex/cut mixing.
ResultsStep cut_grid(std::size_t n, bool mixed) {
    ResultsStep step;
    auto& p = step.cut;
    constexpr int rings[6][4] = {
        {0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {1, 3, 7, 5}, {3, 2, 6, 7}, {2, 0, 4, 6}};
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = 0; k < 8; ++k) {
            const auto point = 8 * i + k;
            const auto q = static_cast<double>(point);
            p.points.insert(p.points.end(),
                            {static_cast<double>(2 * i + (k & 1)),
                             static_cast<double>((k >> 1) & 1),
                             static_cast<double>((k >> 2) & 1)});
            p.connectivity.push_back(static_cast<Index>(point));
            p.T.push_back(273 + q);
            p.U.insert(p.U.end(), {q, 2 * q, 3 * q});
        }
        p.offsets.push_back(static_cast<Index>(8 * (i + 1)));
        for (std::size_t f = 0; f < 6; ++f) {
            for (int k : rings[f])
                p.face_conn.push_back(static_cast<Index>(8 * i) + k);
            p.face_off.push_back(static_cast<Index>(p.face_conn.size()));
            p.poly_faces.push_back(static_cast<Index>(6 * i + f));
        }
        p.poly_off.push_back(static_cast<Index>(6 * (i + 1)));
        p.layer_id.push_back(static_cast<std::int32_t>(i % 3));
        p.material_id.push_back(static_cast<std::int32_t>(i % 2));
        p.cell_kind.push_back(1);
        p.elem_gid.push_back(static_cast<Index>(1000 + i));
        p.volume.push_back(1);
        p.copper_fraction.push_back(0.25);
        p.conductivity_diag.insert(p.conductivity_diag.end(), {1, 2, 3});
    }
    if (mixed) {
        auto& h = step.hex;
        for (std::size_t k = 0; k < 8; ++k) {
            h.points.insert(h.points.end(),
                            {static_cast<double>(10 + (k & 1)),
                             static_cast<double>((k >> 1) & 1),
                             static_cast<double>((k >> 2) & 1)});
            h.T.push_back(900 + static_cast<double>(k));
            h.U.insert(h.U.end(), {double(k), double(2 * k), double(3 * k)});
        }
        h.hex = {0, 1, 3, 2, 4, 5, 7, 6};
        h.layer_id = {2};
        h.material_id = {1};
        h.cell_kind = {0};
        h.elem_gid = {77};
        h.volume = {1};
        h.copper_fraction = {0.5};
        h.conductivity_diag = {4, 5, 6};
    }
    return step;
}

fs::path write_run(const fs::path& run, std::size_t n, bool mixed = false, bool t_only = false) {
    const fs::path stack = fs::path(CHIPCAE_SOURCE_DIR) / "schema/examples/fcbga_demo.stack.json";
    ResultsWriter writer(run, stack, {}, {}, t_only ? std::vector<std::string>{"T"} : names);
    writer.set_mesh({1, 1, 0, static_cast<Index>(n + (mixed ? 1 : 0)), 1, std::string(64, 'a'), 0});
    writer.write_step(0, 0, cut_grid(n, mixed));
    writer.add_summary("warpage_pv", 0, "m", 0);
    writer.add_summary("T_max", n == 0 ? 0 : 273 + double(8 * n - 1), "K", 0);
    writer.add_summary("U_mag_max", 0, "m", 0);
    writer.finalize();
    return run / "out/step-0.vtkhdf";
}

void check_topology(const ResultsPartition& p, std::size_t n) {
    require(p.hex.empty(), "cut read must leave hex empty");
    require(p.points.size() == 24 * n, "cut points.size() must equal 24*N");
    require(p.connectivity.size() == 8 * n, "connectivity.size() must equal 8*N");
    require(p.offsets.size() == n + 1, "offsets.size() must equal N+1");
    require(p.face_conn.size() == 24 * n, "face_conn.size() must equal 24*N");
    require(p.face_off.size() == 6 * n + 1, "face_off.size() must equal 6*N+1");
    require(p.poly_faces.size() == 6 * n, "poly_faces.size() must equal 6*N");
    require(p.poly_off.size() == n + 1, "poly_off.size() must equal N+1");
    // Independent flat expectation for the exact six face rings in the brief.
    constexpr std::array<Index, 24> face = {0, 1, 3, 2, 4, 5, 7, 6, 0, 1, 5, 4,
                                            1, 3, 7, 5, 3, 2, 6, 7, 2, 0, 4, 6};
    for (std::size_t q = 0; q < 8 * n; ++q) {
        near(p.points[3 * q], double(2 * (q / 8) + q % 2), "point x formula");
        near(p.points[3 * q + 1], double((q / 2) % 2), "point y formula");
        near(p.points[3 * q + 2], double((q / 4) % 2), "point z formula");
        require(p.connectivity[q] == static_cast<Index>(q), "connectivity point formula");
    }
    for (std::size_t j = 0; j <= n; ++j) {
        require(p.offsets[j] == static_cast<Index>(8 * j), "cell offsets formula");
        require(p.poly_off[j] == static_cast<Index>(6 * j), "polyhedron offsets formula");
    }
    for (std::size_t j = 0; j <= 6 * n; ++j)
        require(p.face_off[j] == static_cast<Index>(4 * j), "face offsets formula");
    for (std::size_t j = 0; j < 6 * n; ++j)
        require(p.poly_faces[j] == static_cast<Index>(j), "polyhedron face formula");
    for (std::size_t j = 0; j < 24 * n; ++j)
        require(p.face_conn[j] == static_cast<Index>(8 * (j / 24)) + face[j % 24],
                "face ring order formula");
}

void check_fields(const ResultsPartition& p,
                  const std::vector<std::string>& selected,
                  std::size_t n) {
    const auto has = [&](const std::string& name) {
        return std::find(selected.begin(), selected.end(), name) != selected.end();
    };
    const auto size = [&](const auto& values, const std::string& name, std::size_t count) {
        require(values.size() == (has(name) ? count : 0),
                name + ": selected size/unselected empty");
    };
    size(p.T, "T", 8 * n);
    size(p.U, "U", 24 * n);
    size(p.layer_id, "layer_id", n);
    size(p.material_id, "material_id", n);
    size(p.cell_kind, "cell_kind", n);
    size(p.elem_gid, "elem_gid", n);
    size(p.volume, "volume", n);
    size(p.copper_fraction, "copper_fraction", n);
    size(p.conductivity_diag, "conductivity_diag", 3 * n);
    for (std::size_t q = 0; q < 8 * n; ++q) {
        if (has("T"))
            near(p.T[q], 273 + double(q), "T formula");
        if (has("U"))
            for (std::size_t d = 0; d < 3; ++d)
                near(p.U[3 * q + d], double((d + 1) * q), "U formula");
    }
    if (n > 0 && has("T")) {
        near(p.T[0], 273, "T[0]");
        near(p.T.back(), 273 + double(8 * n - 1), "last T");
        if (n >= 2)
            near(p.T[8], 281, "T[8]");
    }
    if (n > 0 && has("U")) {
        near(p.U[3], 1, "U point 1 x");
        near(p.U[4], 2, "U point 1 y");
        near(p.U[5], 3, "U point 1 z");
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (has("layer_id"))
            require(p.layer_id[i] == static_cast<std::int32_t>(i % 3), "layer_id formula");
        if (has("material_id"))
            require(p.material_id[i] == static_cast<std::int32_t>(i % 2), "material_id formula");
        if (has("cell_kind"))
            require(p.cell_kind[i] == 1, "cell_kind formula");
        if (has("elem_gid"))
            require(p.elem_gid[i] == static_cast<Index>(1000 + i), "elem_gid formula");
        if (has("volume"))
            near(p.volume[i], 1, "volume formula");
        if (has("copper_fraction"))
            near(p.copper_fraction[i], 0.25, "copper formula");
        if (has("conductivity_diag"))
            for (std::size_t d = 0; d < 3; ++d)
                near(p.conductivity_diag[3 * i + d], double(d + 1), "conductivity formula");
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

// Reference keeps all seven topology members and all nine fields through the RSS sample.
ResultsPartition reference_all(const fs::path& path) {
    H5 file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    H5 hex(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
    H5 pd(H5Gopen2(hex, "PointData", H5P_DEFAULT), H5Gclose);
    H5 cd(H5Gopen2(hex, "CellData", H5P_DEFAULT), H5Gclose);
    ResultsPartition p;
    p.points = reference_dataset<double>(hex, "Points");
    p.connectivity = reference_dataset<Index>(hex, "Connectivity");
    p.offsets = reference_dataset<Index>(hex, "Offsets");
    p.face_conn = reference_dataset<Index>(hex, "FaceConnectivity");
    p.face_off = reference_dataset<Index>(hex, "FaceOffsets");
    p.poly_faces = reference_dataset<Index>(hex, "PolyhedronToFaces");
    p.poly_off = reference_dataset<Index>(hex, "PolyhedronOffsets");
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
    return p.points.size() + p.connectivity.size() + p.offsets.size() + p.face_conn.size() +
           p.face_off.size() + p.poly_faces.size() + p.poly_off.size() + p.hex.size() + p.T.size() +
           p.U.size() + p.layer_id.size() + p.material_id.size() + p.cell_kind.size() +
           p.elem_gid.size() + p.volume.size() + p.copper_fraction.size() +
           p.conductivity_diag.size();
}

int rss_child(const std::string& mode, const fs::path& path) {
    const auto before = rss_kib(); // Includes ResultsReader construction in the measured interval.
    const auto start = std::chrono::steady_clock::now();
    const auto p = mode == "ref" ? reference_all(path) : ResultsReader(path).read_cut({"T"});
    const auto end = std::chrono::steady_clock::now();
    const auto after = rss_kib();
    // Keep all returned arrays alive through both samples; exclude spawn and teardown time.
    std::cout << std::setprecision(17) << after - before << ' ' << retained_size(p) << ' ' << before
              << ' ' << after << ' ' << std::chrono::duration<double>(end - start).count() << '\n';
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

struct Measurement {
    std::int64_t delta;
    double seconds;
};

Measurement child_measurement(const std::string& executable,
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
    double seconds = 0;
    require(bool(input >> delta >> retained >> before >> after >> seconds) && delta >= 0 &&
                before >= 0 && after - before == delta && std::isfinite(seconds) && seconds > 0,
            "invalid measurement child output");
    std::string extra;
    require(!(input >> extra), "unexpected RSS child output");
    std::cout << "RSS " << mode << ' ' << n << " before=" << before << " after=" << after
              << " delta=" << delta << " retained=" << retained << " seconds=" << seconds << '\n';
    return {delta, seconds};
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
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
                                        child_measurement(executable,
                                                          mode == 0 ? "tonly" : "ref",
                                                          size == 0 ? 12800 : 51200,
                                                          size == 0 ? small : large,
                                                          capture)
                                            .delta);
        }
        slopes[mode] = minima[1] - minima[0]; // Signed slopes; do not clamp negative noise.
    }
    tests.run("M2 reference slope", [&] {
        require(slopes[1] >= 29250, "M2 slope must be >=29250 KiB; measurement invalid");
    });
    tests.run("M1 absolute slope",
              [&] { require(slopes[0] <= 26624, "M1 slope must be <=26624 KiB"); });
    tests.run("M1 relative slope", [&] {
        require(static_cast<double>(slopes[0]) <= 0.80 * static_cast<double>(slopes[1]),
                "M1 slope must be <=0.80*M2");
    });

    std::vector<double> ref_times, new_times;
    // Warm the file cache, then alternate reference/new in fresh processes so one path's
    // allocations and frees cannot bias the other's heap/page-fault cost. Time only the read
    // inside each child, using three samples each (five if very short).
    (void)reference_all(large);
    (void)ResultsReader(large).read_cut({"T"});
    const auto sample = [&] {
        ref_times.push_back(child_measurement(executable, "ref", 51200, large, capture).seconds);
        new_times.push_back(child_measurement(executable, "tonly", 51200, large, capture).seconds);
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

// Check the digest and live objects even when an assertion or a reader operation throws.
void reading(const fs::path& path, const std::function<void(const ResultsReader&)>& call) {
    const auto before = chipcae::io::file_sha256(path);
    require(before.has_value(), "initial file SHA-256 must succeed");
    const auto baseline = H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL);
    require(baseline >= 0, "HDF5 baseline object count");
    std::exception_ptr failure;
    try {
        // A malformed cut must never invalidate valid hex headers.
        const ResultsReader reader(path);
        call(reader);
    } catch (...) {
        failure = std::current_exception();
    }
    const auto after = chipcae::io::file_sha256(path);
    require(after.has_value() && before->hex == after->hex && before->bytes == after->bytes,
            "reader must preserve SHA-256 digest and file bytes");
    require(H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL) == baseline,
            "reader success/failure must return HDF5 objects exactly to baseline");
    if (failure)
        std::rethrow_exception(failure);
}

// Replace a dataset, using HDF5's conversion only in the synthetic fixture mutator.
template <class T>
void replace(hid_t file,
             const std::string& name,
             const std::vector<hsize_t>& dims,
             const std::vector<T>& values,
             hid_t datatype = chipcae::hdf_detail::native<T>()) {
    const auto path = "/VTKHDF/cut/" + name;
    check(H5Ldelete(file, path.c_str(), H5P_DEFAULT));
    H5 space(dims.empty() ? H5Screate(H5S_SCALAR)
                          : H5Screate_simple(static_cast<int>(dims.size()), dims.data(), nullptr),
             H5Sclose);
    H5 data(H5Dcreate2(file, path.c_str(), datatype, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT),
            H5Dclose);
    const auto count = H5Sget_simple_extent_npoints(space);
    require(count >= 0 && static_cast<unsigned long long>(count) == values.size(),
            "fixture mutation values must match dataspace");
    if (!values.empty())
        check(H5Dwrite(
            data, chipcae::hdf_detail::native<T>(), H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()));
}

void correctness(Checks& tests,
                 const fs::path& full,
                 const fs::path& empty,
                 const fs::path& t_only) {
    tests.run("cut field names exact order and stable repeats", [&] {
        reading(full, [&](const ResultsReader& reader) {
            require(reader.cut_field_names() == names, "cut names: PointData then CellData");
            require(reader.cut_field_names() == names, "cut names stable repeat");
        });
    });
    std::vector<std::vector<std::string>> selections = {
        {"T"}, {"U", "layer_id"}, {}, names, {"T", "T", "layer_id", "layer_id"}};
    for (const auto& name : names)
        selections.push_back({name});
    for (std::size_t i = 0; i < selections.size(); ++i)
        tests.run("cut subset formulas " + std::to_string(i), [&, i] {
            reading(full, [&](const ResultsReader& reader) {
                const auto p = reader.read_cut(selections[i]);
                check_topology(p, 4);
                check_fields(p, selections[i], 4);
            });
        });
    tests.run("duplicate selections equal single selections", [&] {
        reading(full, [&](const ResultsReader& reader) {
            const auto one = reader.read_cut(names);
            auto twice = names;
            twice.insert(twice.end(), names.begin(), names.end());
            const auto two = reader.read_cut(twice);
            check_topology(one, 4);
            check_topology(two, 4);
            check_fields(one, names, 4);
            check_fields(two, names, 4);
        });
    });
    for (const auto* name : {"t", "unknown_cut_field"})
        tests.run(std::string("unknown/case sensitive request ") + name, [&] {
            reading(full, [&](const ResultsReader& reader) {
                runtime_error_with([&] { (void)reader.read_cut({name}); }, name);
                runtime_error_with([&] { (void)reader.read_cut({"T", name}); }, name);
                runtime_error_with([&] { (void)reader.read_cut({name, "T"}); }, name);
            });
        });
    tests.run("Writer omitted U throws with requested name", [&] {
        reading(t_only, [&](const ResultsReader& reader) {
            check_topology(reader.read_cut({"T"}), 4);
            check_fields(reader.read_cut({"T"}), {"T"}, 4);
            runtime_error_with([&] { (void)reader.read_cut({"U"}); }, "U");
        });
    });
    // Catch a field-table entry that silently accepts a missing dataset or opens every field.
    for (const auto& name : names)
        tests.run("missing requested cut field " + name, [&] {
            const auto missing = variant(full, "missing-field-" + name, [&](hid_t file) {
                const auto path = std::string("/VTKHDF/cut/") +
                                  (name == "T" || name == "U" ? "PointData/" : "CellData/") + name;
                check(H5Ldelete(file, path.c_str(), H5P_DEFAULT));
            });
            auto remaining = names;
            remaining.erase(std::find(remaining.begin(), remaining.end(), name));
            reading(missing, [&](const ResultsReader& reader) {
                runtime_error_with([&] { (void)reader.read_cut({name}); }, name);
                runtime_error_with([&] { (void)reader.read_cut({"T", name, name}); }, name);
                runtime_error_with([&] { (void)reader.read_cut({name, "U"}); }, name);
                require(reader.cut_field_names() == remaining,
                        "enumeration must omit the missing dataset " + name);
                for (const auto& selected : std::vector<std::vector<std::string>>{{}, remaining}) {
                    const auto p = reader.read_cut(selected);
                    check_topology(p, 4);
                    check_fields(p, selected, 4);
                }
            });
        });
    tests.run("empty Writer cut counts and preserved zero offsets", [&] {
        H5 file(H5Fopen(empty.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
        H5 cut(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
        for (const auto* count : {"NumberOfPoints",
                                  "NumberOfCells",
                                  "NumberOfConnectivityIds",
                                  "NumberOfFaces",
                                  "NumberOfFaceConnectivityIds",
                                  "NumberOfPolyhedronToFaceIds"})
            require(reference_dataset<Index>(cut, count) == std::vector<Index>{0},
                    std::string("empty Writer count ") + count);
        reading(empty, [&](const ResultsReader& reader) {
            const std::vector<std::string> empty_names = {
                "T", "U", "cell_kind", "elem_gid", "layer_id", "material_id", "volume"};
            require(reader.cut_field_names() == empty_names, "empty Writer names still enumerable");
            for (const auto& selected :
                 std::vector<std::vector<std::string>>{{}, {"T"}, empty_names}) {
                const auto p = reader.read_cut(selected);
                check_topology(p, 0);
                check_fields(p, selected, 0);
            }
        });
    });
    tests.run("mixed block read_hex regression", [&] {
        reading(full, [&](const ResultsReader& reader) {
            const auto h = reader.read_hex(names);
            require(h.hex == std::vector<Index>{0, 1, 3, 2, 4, 5, 7, 6}, "known hex order");
            require(h.connectivity.empty() && h.offsets.empty() && h.face_conn.empty() &&
                        h.face_off.empty() && h.poly_faces.empty() && h.poly_off.empty(),
                    "read_hex leaves all cut members empty");
            require(h.points.size() == 24 && h.T.size() == 8 && h.U.size() == 24,
                    "hex point field sizes");
            for (std::size_t k = 0; k < 8; ++k) {
                near(h.points[3 * k], double(10 + k % 2), "hex x");
                near(h.points[3 * k + 1], double((k / 2) % 2), "hex y");
                near(h.points[3 * k + 2], double((k / 4) % 2), "hex z");
                near(h.T[k], 900 + double(k), "hex T");
                for (std::size_t d = 0; d < 3; ++d)
                    near(h.U[3 * k + d], double((d + 1) * k), "hex U");
            }
            require(h.layer_id == std::vector<std::int32_t>{2} &&
                        h.material_id == std::vector<std::int32_t>{1} &&
                        h.cell_kind == std::vector<std::int32_t>{0} &&
                        h.elem_gid == std::vector<Index>{77},
                    "hex integer fields");
            require(h.volume.size() == 1 && h.copper_fraction.size() == 1 &&
                        h.conductivity_diag.size() == 3,
                    "hex diagnostic sizes");
            near(h.volume[0], 1, "hex volume");
            near(h.copper_fraction[0], 0.5, "hex copper");
            for (std::size_t d = 0; d < 3; ++d)
                near(h.conductivity_diag[d], double(4 + d), "hex conductivity");
        });
    });
    tests.run("enumeration unsigned bytes, duplicate names, groups and unmappable datasets", [&] {
        const std::string high(1, static_cast<char>(0xc3));
        const auto extra = variant(full, "extra-names", [&](hid_t file) {
            H5 pd(H5Gopen2(file, "/VTKHDF/cut/PointData", H5P_DEFAULT), H5Gclose);
            H5 cd(H5Gopen2(file, "/VTKHDF/cut/CellData", H5P_DEFAULT), H5Gclose);
            check(H5Lmove(pd, "U", pd, high.c_str(), H5P_DEFAULT, H5P_DEFAULT));
            check(H5Lcreate_hard(pd, "T", cd, "T", H5P_DEFAULT, H5P_DEFAULT));
            check(H5Lcreate_hard(pd, "T", pd, "z_future", H5P_DEFAULT, H5P_DEFAULT));
            H5 group(H5Gcreate2(pd, "A_group", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT), H5Gclose);
        });
        reading(extra, [&](const ResultsReader& reader) {
            auto expected = names;
            expected.insert(expected.begin() + 2, "T");
            expected[1] = "z_future";
            expected.insert(expected.begin() + 2, high);
            require(reader.cut_field_names() == expected,
                    "unsigned-byte order, PointData before CellData, cross-group duplicate");
            runtime_error_with([&] { (void)reader.read_cut({"z_future"}); }, "z_future");
        });
    });
    tests.run("hex and cut enumerate their own datasets only", [&] {
        const auto distinct = variant(full, "distinct-names", [&](hid_t file) {
            check(H5Lmove(file,
                          "/VTKHDF/hex/PointData/T",
                          file,
                          "/VTKHDF/hex/PointData/hex_only",
                          H5P_DEFAULT,
                          H5P_DEFAULT));
            check(H5Lmove(file,
                          "/VTKHDF/cut/PointData/T",
                          file,
                          "/VTKHDF/cut/PointData/cut_only",
                          H5P_DEFAULT,
                          H5P_DEFAULT));
        });
        reading(distinct, [&](const ResultsReader& reader) {
            auto hex_names = names;
            hex_names.erase(hex_names.begin());
            hex_names.insert(hex_names.begin() + 1, "hex_only");
            auto cut_names = names;
            cut_names.erase(cut_names.begin());
            cut_names.insert(cut_names.begin() + 1, "cut_only");
            require(reader.field_names() == hex_names, "field_names reflects hex alone");
            require(reader.cut_field_names() == cut_names, "cut names reflect cut alone");
        });
    });
    tests.run("unrequested malformed U is neither read nor validated", [&] {
        const auto bad = variant(full, "unrequested-U", [&](hid_t file) {
            replace<double>(file, "PointData/U", {32, 2}, std::vector<double>(64));
        });
        reading(bad, [&](const ResultsReader& reader) {
            require(reader.cut_field_names() == names, "enumeration ignores payload shapes");
            for (const auto& selected : std::vector<std::vector<std::string>>{{"T"}, {}}) {
                const auto p = reader.read_cut(selected);
                check_topology(p, 4);
                check_fields(p, selected, 4);
            }
            runtime_error_with([&] { (void)reader.read_cut({"U"}); }, "U");
        });
    });
    tests.run("enumeration never reads an unavailable field payload", [&] {
        const auto missing_payload = full.parent_path() / "absent-U-raw";
        const auto external = variant(full, "external-U", [&](hid_t file) {
            check(H5Ldelete(file, "/VTKHDF/cut/PointData/U", H5P_DEFAULT));
            const hsize_t dims[] = {32, 3};
            H5 space(H5Screate_simple(2, dims, nullptr), H5Sclose);
            H5 properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
            check(H5Pset_external(properties, missing_payload.c_str(), 0, H5F_UNLIMITED));
            H5 data(H5Dcreate2(file,
                               "/VTKHDF/cut/PointData/U",
                               H5T_NATIVE_DOUBLE,
                               space,
                               H5P_DEFAULT,
                               properties,
                               H5P_DEFAULT),
                    H5Dclose);
        });
        // Prove the mutation fails on a real payload read, rather than relying on its name.
        {
            H5 file(H5Fopen(external.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
            H5 cut(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
            runtime_error_with([&] { (void)reference_dataset<double>(cut, "PointData/U"); }, "");
        }
        reading(external, [&](const ResultsReader& reader) {
            require(reader.cut_field_names() == names, "enumeration must only inspect metadata");
            for (const auto& selected : std::vector<std::vector<std::string>>{{"T"}, {}}) {
                const auto p = reader.read_cut(selected);
                check_topology(p, 4);
                check_fields(p, selected, 4);
            }
            runtime_error_with([&] { (void)reader.read_cut({"U"}); }, "U");
        });
        require(!fs::exists(missing_payload), "read-only operations must not create external data");
    });
    tests.run("repeated successes and failures never leak HDF5 objects", [&] {
        for (int repeat = 0; repeat < 20; ++repeat)
            reading(full, [&](const ResultsReader& reader) {
                const auto baseline = H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL);
                require(reader.cut_field_names() == names, "repeated cut enumeration");
                require(H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL) == baseline, "enumeration leak");
                check_topology(reader.read_cut({"T"}), 4);
                require(H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL) == baseline, "success leak");
                runtime_error_with([&] { (void)reader.read_cut({"no_field"}); }, "no_field");
                require(H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_ALL) == baseline, "failure leak");
                check_fields(reader.read_cut({"U"}), {"U"}, 4);
            });
    });
}

void boundaries(Checks& tests, const fs::path& source) {
    std::size_t serial = 0;
    const auto rejected = [&](const std::string& description,
                              const std::function<void(hid_t)>& edit,
                              const std::vector<std::string>& fields = std::vector<std::string>{}) {
        tests.run(description, [&] {
            const auto bad = variant(source, "invalid-" + std::to_string(serial++), edit);
            for (int repeat = 0; repeat < 3; ++repeat)
                reading(bad, [&](const ResultsReader& reader) {
                    runtime_error_with([&] { (void)reader.read_cut(fields); },
                                       fields.empty() ? "" : fields[0]);
                });
        });
    };
    rejected("missing cut is deferred until read_cut",
             [](hid_t file) { check(H5Ldelete(file, "/VTKHDF/cut", H5P_DEFAULT)); });
    rejected("wrong cut Type is deferred until read_cut", [](hid_t file) {
        H5 group(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
        H5 attr(H5Aopen(group, "Type", H5P_DEFAULT), H5Aclose);
        H5 type(H5Aget_type(attr), H5Tclose);
        std::vector<char> value(H5Tget_size(type), '\0');
        value[0] = 'x';
        check(H5Awrite(attr, type, value.data()));
    });
    // Valid hex headers must not hide missing, non-string or malformed cut Type metadata.
    const std::array<std::string, 5> bad_types = {
        "missing", "integer", "rank-one", "variable-length", "truncated"};
    for (std::size_t mode = 0; mode < bad_types.size(); ++mode)
        rejected("invalid cut Type " + bad_types[mode], [=](hid_t file) {
            H5 group(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
            check(H5Adelete(group, "Type"));
            if (mode == 0)
                return;
            const hsize_t one = 1;
            H5 space(mode == 2 ? H5Screate_simple(1, &one, nullptr) : H5Screate(H5S_SCALAR),
                     H5Sclose);
            H5 type(H5Tcopy(mode == 1 ? H5T_NATIVE_INT : H5T_C_S1), H5Tclose);
            constexpr char value[] = "UnstructuredGrid";
            if (mode != 1)
                check(H5Tset_size(type,
                                  mode == 3   ? H5T_VARIABLE
                                  : mode == 4 ? sizeof(value) - 1
                                              : sizeof(value)));
            H5 attr(H5Acreate2(group, "Type", type, space, H5P_DEFAULT, H5P_DEFAULT), H5Aclose);
            if (mode == 1) {
                const int number = 42;
                check(H5Awrite(attr, type, &number));
            } else if (mode == 3) {
                const char* text = value;
                check(H5Awrite(attr, type, &text));
            } else {
                check(H5Awrite(attr, type, value));
            }
        });
    for (int mode = 0; mode < 7; ++mode)
        rejected("invalid cut Version " + std::to_string(mode), [=](hid_t file) {
            H5 group(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
            check(H5Adelete(group, "Version"));
            if (mode == 0)
                return;
            const std::vector<hsize_t> dims = mode == 1   ? std::vector<hsize_t>{}
                                              : mode == 2 ? std::vector<hsize_t>{1, 2}
                                              : mode == 3 ? std::vector<hsize_t>{1}
                                                          : std::vector<hsize_t>{2};
            H5 space(dims.empty()
                         ? H5Screate(H5S_SCALAR)
                         : H5Screate_simple(static_cast<int>(dims.size()), dims.data(), nullptr),
                     H5Sclose);
            H5 attr(H5Acreate2(group,
                               "Version",
                               mode == 4 ? H5T_NATIVE_DOUBLE : H5T_NATIVE_INT,
                               space,
                               H5P_DEFAULT,
                               H5P_DEFAULT),
                    H5Aclose);
            const int value[2] = {mode == 5 ? 3 : 2, mode == 6 ? 9 : 8};
            check(H5Awrite(attr, H5T_NATIVE_INT, value));
        });
    for (const auto* name : {"NumberOfPoints",
                             "NumberOfCells",
                             "NumberOfConnectivityIds",
                             "NumberOfFaces",
                             "NumberOfFaceConnectivityIds",
                             "NumberOfPolyhedronToFaceIds"}) {
        const Index expected = std::string(name) == "NumberOfPoints"                ? 32
                               : std::string(name) == "NumberOfCells"               ? 4
                               : std::string(name) == "NumberOfConnectivityIds"     ? 32
                               : std::string(name) == "NumberOfFaceConnectivityIds" ? 96
                                                                                    : 24;
        for (int mode = 0; mode < 8; ++mode)
            rejected(std::string("invalid count ") + name + " " + std::to_string(mode),
                     [=](hid_t file) {
                         if (mode == 0) {
                             check(H5Ldelete(
                                 file, (std::string("/VTKHDF/cut/") + name).c_str(), H5P_DEFAULT));
                             return;
                         }
                         if (mode == 7) {
                             replace<Index>(file, name, {1}, {0}, H5T_NATIVE_UINT64);
                             H5 data(H5Dopen2(file,
                                              (std::string("/VTKHDF/cut/") + name).c_str(),
                                              H5P_DEFAULT),
                                     H5Dclose);
                             const auto value = std::numeric_limits<std::uint64_t>::max();
                             check(H5Dwrite(
                                 data, H5T_NATIVE_UINT64, H5S_ALL, H5S_ALL, H5P_DEFAULT, &value));
                             return;
                         }
                         const std::vector<hsize_t> dims = mode == 1   ? std::vector<hsize_t>{}
                                                           : mode == 2 ? std::vector<hsize_t>{1, 1}
                                                           : mode == 3 ? std::vector<hsize_t>{2}
                                                                       : std::vector<hsize_t>{1};
                         replace<Index>(file,
                                        name,
                                        dims,
                                        std::vector<Index>(mode == 3 ? 2 : 1,
                                                           mode == 5   ? -1
                                                           : mode == 6 ? expected + 1
                                                                       : expected),
                                        mode == 4 ? H5T_NATIVE_DOUBLE : H5T_NATIVE_INT64);
                     });
    }
    struct Shape {
        const char* name;
        std::vector<hsize_t> dims;
        const char* request = "";
    };
    std::vector<Shape> shapes = {{"Points", {96}},
                                 {"Points", {32, 2}},
                                 {"Points", {31, 3}},
                                 {"Types", {2, 2}},
                                 {"Types", {3}}};
    for (const auto* name : {"Connectivity",
                             "Offsets",
                             "FaceConnectivity",
                             "FaceOffsets",
                             "PolyhedronToFaces",
                             "PolyhedronOffsets"}) {
        const hsize_t length = std::string(name) == "Connectivity"        ? 32
                               : std::string(name) == "FaceConnectivity"  ? 96
                               : std::string(name) == "FaceOffsets"       ? 25
                               : std::string(name) == "PolyhedronToFaces" ? 24
                                                                          : 5;
        shapes.push_back({name, {length, 1}});
        shapes.push_back({name, {}});
    }
    for (const auto& name : names) {
        const bool point = name == "T" || name == "U";
        const bool vector = name == "U" || name == "conductivity_diag";
        const hsize_t tuples = point ? 32 : 4;
        // Request shapes independently test both tuple and component validation.
        shapes.push_back(
            {name.c_str(),
             vector ? std::vector<hsize_t>{tuples - 1, 3} : std::vector<hsize_t>{tuples - 1},
             name.c_str()});
        shapes.push_back(
            {name.c_str(),
             vector ? std::vector<hsize_t>{tuples, 2} : std::vector<hsize_t>{tuples, 1},
             name.c_str()});
    }
    for (const auto& shape : shapes)
        rejected(
            std::string("malformed shape ") + shape.name + " case " + std::to_string(serial),
            [&](hid_t file) {
                std::size_t count = 1;
                for (const auto dim : shape.dims)
                    count *= static_cast<std::size_t>(dim);
                const bool field = shape.request[0] != '\0';
                const auto name = field ? std::string(shape.request == std::string("T") ||
                                                              shape.request == std::string("U")
                                                          ? "PointData/"
                                                          : "CellData/") +
                                              shape.name
                                        : std::string(shape.name);
                if (!field && name != "Points") {
                    H5 cut(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
                    auto values = reference_dataset<Index>(cut, shape.name);
                    values.resize(count, 42);
                    replace<Index>(file, name, shape.dims, values);
                } else {
                    replace<double>(file, name, shape.dims, std::vector<double>(count, 42));
                }
            },
            shape.request[0] == '\0' ? std::vector<std::string>{}
                                     : std::vector<std::string>{shape.request});
    for (const auto* name : {"Points",
                             "Connectivity",
                             "Offsets",
                             "FaceConnectivity",
                             "FaceOffsets",
                             "PolyhedronToFaces",
                             "PolyhedronOffsets",
                             "Types"})
        rejected(std::string("missing topology ") + name, [=](hid_t file) {
            check(H5Ldelete(file, (std::string("/VTKHDF/cut/") + name).c_str(), H5P_DEFAULT));
        });
    for (const auto* name : {"Offsets", "FaceOffsets", "PolyhedronOffsets"}) {
        for (int mode = 0; mode < 7; ++mode)
            rejected(std::string("invalid offsets ") + name + " " + std::to_string(mode),
                     [=](hid_t file) {
                         H5 cut(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
                         auto values = reference_dataset<Index>(cut, name);
                         if (mode == 0)
                             values.clear();
                         if (mode == 1)
                             values.front() = 1;
                         if (mode == 2)
                             values[2] = values[1] - 1;
                         if (mode == 3)
                             --values.back();
                         if (mode == 4)
                             values[1] = -1;
                         if (mode == 5)
                             ++values.back();
                         if (mode == 6)
                             values.erase(values.begin() + 1); // Valid endpoints, wrong count.
                         replace<Index>(file, name, {static_cast<hsize_t>(values.size())}, values);
                     });
    }
    for (const auto* name : {"Connectivity", "FaceConnectivity", "PolyhedronToFaces"})
        for (Index value : {Index(-1), Index(32), std::numeric_limits<Index>::max()})
            rejected(std::string("invalid reference ") + name + " " + std::to_string(value),
                     [=](hid_t file) {
                         H5 cut(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
                         auto values = reference_dataset<Index>(cut, name);
                         values[0] =
                             std::string(name) == "PolyhedronToFaces" && value == 32 ? 24 : value;
                         replace<Index>(file, name, {static_cast<hsize_t>(values.size())}, values);
                     });
    rejected("non-polyhedron Types rejected",
             [](hid_t file) { replace<Index>(file, "Types", {4}, {42, 42, 12, 42}); });
    // Narrowing Types must never wrap an invalid integer to the polyhedron code 42.
    for (Index value : {std::numeric_limits<Index>::min(),
                        Index(-214),
                        Index(298),
                        std::numeric_limits<Index>::max()})
        rejected("wide integer Types rejected " + std::to_string(value),
                 [=](hid_t file) { replace<Index>(file, "Types", {4}, {42, 42, value, 42}); });
    rejected("unsigned overflow Types rejected", [](hid_t file) {
        replace<Index>(file, "Types", {4}, {42, 42, 42, 42}, H5T_NATIVE_UINT64);
        H5 dataset(H5Dopen2(file, "/VTKHDF/cut/Types", H5P_DEFAULT), H5Dclose);
        const std::array<std::uint64_t, 4> values = {
            42, 42, std::numeric_limits<std::uint64_t>::max(), 42};
        check(H5Dwrite(dataset, H5T_NATIVE_UINT64, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()));
    });
    for (const auto* name : {"Connectivity", "FaceConnectivity", "PolyhedronToFaces"})
        rejected(std::string("minimum signed reference ") + name, [=](hid_t file) {
            H5 cut(H5Gopen2(file, "/VTKHDF/cut", H5P_DEFAULT), H5Gclose);
            auto values = reference_dataset<Index>(cut, name);
            values[values.size() / 2] = std::numeric_limits<Index>::min();
            replace<Index>(file, name, {static_cast<hsize_t>(values.size())}, values);
        });
    tests.run("wide integer polyhedron Types remain supported", [&] {
        const auto wide = variant(source, "wide-valid-types", [](hid_t file) {
            replace<Index>(file, "Types", {4}, {42, 42, 42, 42});
        });
        reading(wide, [&](const ResultsReader& reader) {
            const auto p = reader.read_cut({"T"});
            check_topology(p, 4);
            check_fields(p, {"T"}, 4);
        });
    });
    rejected("floating Types rejected even when values equal 42",
             [](hid_t file) { replace<double>(file, "Types", {4}, {42, 42, 42, 42}); });
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 5 && std::string(argv[1]) == "rss_dispatch") {
            // A second spawn removes the fixture-generating parent's inherited RSS high-water mark.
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
            require(std::string(argv[3]) == "12800" || std::string(argv[3]) == "51200",
                    "unknown RSS cut count");
            return rss_child(mode, argv[4]);
        }
        require(argc == 1, "unexpected arguments");
        TemporaryDirectory temporary;
        const auto full = write_run(temporary.path / "mixed", 4, true);
        const auto empty = write_run(temporary.path / "empty", 0);
        const auto t_only = write_run(temporary.path / "t-only", 4, false, true);
        const auto small = write_run(temporary.path / "small", 12800);
        const auto large = write_run(temporary.path / "large", 51200);
        Checks tests;
        for (const auto& fixture : std::vector<std::pair<fs::path, std::size_t>>{
                 {full, 4}, {small, 12800}, {large, 51200}})
            tests.run("independent reference formulas N=" + std::to_string(fixture.second), [&] {
                reading(fixture.first, [&](const ResultsReader&) {
                    const auto p = reference_all(fixture.first);
                    check_topology(p, fixture.second);
                    check_fields(p, names, fixture.second);
                });
            });
        correctness(tests, full, empty, t_only);
        boundaries(tests, full);
        for (const auto& fixture :
             std::vector<std::pair<fs::path, std::size_t>>{{small, 12800}, {large, 51200}})
            tests.run("selected large fixture formulas N=" + std::to_string(fixture.second), [&] {
                reading(fixture.first, [&](const ResultsReader& reader) {
                    const auto p = reader.read_cut({"T"});
                    check_topology(p, fixture.second);
                    check_fields(p, {"T"}, fixture.second);
                });
            });
        tests.run("efficiency harness", [&] {
            reading(small, [&](const ResultsReader&) {
                reading(large, [&](const ResultsReader&) {
                    efficiency(tests, argv[0], small, large, temporary.path / "rss.txt");
                });
            });
        });
        require(tests.failures == 0, std::to_string(tests.failures) + " acceptance checks failed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "vtsc_cut_read: " << error.what() << '\n';
        return 1;
    }
}
