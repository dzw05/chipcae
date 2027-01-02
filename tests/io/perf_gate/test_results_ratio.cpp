#include "chipcae/io/vtkhdf_results.hpp"
#include "chipcae/io/vtkhdf_results_reader.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <hdf5.h>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using chipcae::io::ResultsPartition;
using chipcae::io::ResultsReader;
using chipcae::io::ResultsStep;
using chipcae::io::ResultsWriter;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}
bool gate_exceeds(double ratio, double limit) {
    return !std::isfinite(ratio) || ratio > limit;
}
void check_gate() {
    require(gate_exceeds(7.01, 7.0), "gate must reject 7.01 > 7.0");
    require(!gate_exceeds(7.0, 7.0), "gate must accept equality");
    require(!gate_exceeds(0.5, 3.5), "gate must accept 0.5 <= 3.5");
    require(gate_exceeds(std::numeric_limits<double>::quiet_NaN(), 3.5), "gate must reject NaN");
}
class TempDir {
public:
    TempDir() {
        std::random_device random;
        for (int attempt = 0; attempt < 100; ++attempt) {
            auto candidate =
                fs::temp_directory_path() / ("chipcae-iopg-results-" + std::to_string(random()) +
                                             "-" + std::to_string(random()));
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("cannot create unique temporary directory");
    }
    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    fs::path path;
};
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
double median(std::array<double, 6> samples) {
    std::sort(samples.begin(), samples.end());
    return (samples[2] + samples[3]) / 2.0;
}

// Independent C API ownership: normal closes are checked; unwinding closes best effort.
class H5Handle {
public:
    H5Handle(hid_t id, herr_t (*close)(hid_t)) : id_(id), close_(close) {
        require(id >= 0, "HDF5 handle creation/open failed");
    }
    ~H5Handle() {
        if (id_ >= 0)
            close_(id_);
    }
    H5Handle(const H5Handle&) = delete;
    H5Handle& operator=(const H5Handle&) = delete;
    operator hid_t() const { return id_; }
    void close() {
        const auto id = id_;
        id_ = -1;
        require(close_(id) >= 0, "HDF5 close failed");
    }

private:
    hid_t id_;
    herr_t (*close_)(hid_t);
};
struct Dataset {
    const char* name;
    hid_t type;
    std::size_t count;
    const void* data;
};
std::array<Dataset, 9> datasets(const ResultsPartition& p) {
    static_assert(sizeof(chipcae::Index) == 8);
    static_assert(sizeof(double) == 8);
    return {{{"Points", H5T_NATIVE_DOUBLE, p.points.size(), p.points.data()},
             {"Connectivity", H5T_NATIVE_INT64, p.hex.size(), p.hex.data()},
             {"T", H5T_NATIVE_DOUBLE, p.T.size(), p.T.data()},
             {"U", H5T_NATIVE_DOUBLE, p.U.size(), p.U.data()},
             {"layer_id", H5T_NATIVE_INT32, p.layer_id.size(), p.layer_id.data()},
             {"material_id", H5T_NATIVE_INT32, p.material_id.size(), p.material_id.data()},
             {"cell_kind", H5T_NATIVE_INT32, p.cell_kind.size(), p.cell_kind.data()},
             {"elem_gid", H5T_NATIVE_INT64, p.elem_gid.size(), p.elem_gid.data()},
             {"volume", H5T_NATIVE_DOUBLE, p.volume.size(), p.volume.data()}}};
}
void raw_write(const fs::path& path, const ResultsStep& step) {
    H5Handle file(H5Fcreate(path.string().c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT),
                  H5Fclose);
    for (const auto& d : datasets(step.hex)) {
        const hsize_t count = d.count;
        H5Handle space(H5Screate_simple(1, &count, nullptr), H5Sclose);
        H5Handle dataset(
            H5Dcreate2(file, d.name, d.type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT),
            H5Dclose);
        require(H5Dwrite(dataset, d.type, H5S_ALL, H5S_ALL, H5P_DEFAULT, d.data) >= 0,
                std::string("H5Dwrite failed: ") + d.name);
        dataset.close();
        space.close();
    }
    file.close();
}
// Preserve the archived reference's per-dataset allocation/read/destruction lifecycle.
// Validation is enabled only outside timing, and never calls the product reader.
void raw_read(const fs::path& path, const ResultsStep& step, bool validate = false) {
    H5Handle file(H5Fopen(path.string().c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    if (validate) {
        H5G_info_t info{};
        require(H5Gget_info(file, &info) >= 0 && info.nlinks == 9,
                "raw reference must contain exactly nine datasets");
    }
    for (const auto& d : datasets(step.hex)) {
        H5Handle dataset(H5Dopen2(file, d.name, H5P_DEFAULT), H5Dclose);
        H5Handle space(H5Dget_space(dataset), H5Sclose);
        hsize_t count = 0;
        require(H5Sget_simple_extent_ndims(space) == 1, "raw dataset must be one dimensional");
        require(H5Sget_simple_extent_dims(space, &count, nullptr) == 1, "raw extent read failed");
        H5Handle type(H5Dget_type(dataset), H5Tclose);
        const auto width = H5Tget_size(type);
        require(width > 0 && count <= std::numeric_limits<std::size_t>::max() / width,
                "invalid raw dataset size");
        std::vector<char> buffer(static_cast<std::size_t>(count) * width);
        require(H5Dread(dataset, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, buffer.data()) >= 0,
                std::string("H5Dread failed: ") + d.name);
        if (validate) {
            require(count == d.count, std::string("raw element count mismatch: ") + d.name);
            require(H5Tequal(type, d.type) > 0, std::string("raw type mismatch: ") + d.name);
            require(std::memcmp(buffer.data(), d.data, buffer.size()) == 0,
                    std::string("raw round trip mismatch: ") + d.name);
        }
        type.close();
        space.close();
        dataset.close();
    }
    file.close();
}
ResultsStep make_step(std::size_t n) {
    ResultsStep step;
    auto& p = step.hex;
    p.points.resize(24 * n);
    for (std::size_t i = 0; i < p.points.size(); ++i)
        p.points[i] = 0.001 * static_cast<double>(i % 1000) + static_cast<double>(i / 3000);
    p.hex.resize(8 * n);
    std::iota(p.hex.begin(), p.hex.end(), chipcae::Index{0});
    p.T.assign(8 * n, 300.0);
    p.U.assign(24 * n, 1e-6);
    p.layer_id.assign(n, 1);
    p.material_id.assign(n, 2);
    p.cell_kind.assign(n, 0);
    p.elem_gid.resize(n);
    std::iota(p.elem_gid.begin(), p.elem_gid.end(), chipcae::Index{0});
    p.volume.assign(n, 1e-12);
    return step;
}
void same_values(const std::vector<double>& actual,
                 const std::vector<double>& expected,
                 const char* name) {
    require(actual.size() == expected.size(), std::string(name) + " length mismatch");
    for (std::size_t i = 0; i < actual.size(); ++i)
        require(std::isfinite(actual[i]) && std::isfinite(expected[i]) &&
                    std::abs(actual[i] - expected[i]) <= 1e-12,
                std::string(name) + " value mismatch at " + std::to_string(i));
}
const std::vector<std::string> fields{
    "T", "U", "layer_id", "material_id", "cell_kind", "elem_gid", "volume"};
struct Measurement {
    std::size_t n;
    double write, raw_write, read, raw_read;
    double write_ratio() const { return write / raw_write; }
    double read_ratio() const { return read / raw_read; }
};
Measurement measure(std::size_t n) {
    TempDir temp;
    const auto stackup = temp.path / "stackup.json";
    {
        std::ofstream out(stackup);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << "{}";
        out.close();
    }
    const auto step = make_step(n);
    const auto correctness = temp.path / "correctness";
    fs::create_directories(correctness / "out");
    {
        ResultsWriter writer(correctness, stackup);
        writer.write_step(0, 0.0, step);
        const auto part = ResultsReader(correctness / "out/step-0.vtkhdf").read_hex(fields);
        same_values(part.points, step.hex.points, "points");
        same_values(part.T, step.hex.T, "T");
        raw_write(correctness / "raw.h5", step);
        raw_read(correctness / "raw.h5", step, true);
    }
    fs::remove_all(correctness);
    std::array<double, 6> writes{}, raw_writes{}, reads{}, raw_reads{};
    for (std::size_t round = 0; round < 7; ++round) {
        const auto run = temp.path / ("round-" + std::to_string(round));
        fs::create_directories(run / "out");
        {
            ResultsWriter writer(run, stackup);
            auto start = Clock::now();
            writer.write_step(0, 0.0, step);
            const auto write_seconds = elapsed(start);
            start = Clock::now();
            raw_write(run / "raw.h5", step);
            const auto raw_write_seconds = elapsed(start);
            ResultsReader reader(run / "out/step-0.vtkhdf");
            start = Clock::now();
            const auto part = reader.read_hex(fields);
            const auto read_seconds = elapsed(start);
            require(part.points.size() == step.hex.points.size() &&
                        part.T.size() == step.hex.T.size(),
                    "timed read returned incomplete partition");
            start = Clock::now();
            raw_read(run / "raw.h5", step);
            const auto raw_read_seconds = elapsed(start);
            if (round > 0) {
                writes[round - 1] = write_seconds;
                raw_writes[round - 1] = raw_write_seconds;
                reads[round - 1] = read_seconds;
                raw_reads[round - 1] = raw_read_seconds;
            }
        }
        fs::remove_all(run);
    }
    return {n, median(writes), median(raw_writes), median(reads), median(raw_reads)};
}
void check_measurement(const Measurement& m) {
    const auto scale = "N=" + std::to_string(m.n) + ": ";
    require(m.raw_write >= 0.001, scale + "raw-write median below 1 ms; increase N");
    require(m.raw_read >= 0.001, scale + "raw-read median below 1 ms; increase N");
    require(!gate_exceeds(m.write_ratio(), 11.0),
            scale + "write_ratio=" + std::to_string(m.write_ratio()) + " exceeds 11.0");
    require(!gate_exceeds(m.read_ratio(), 3.5),
            scale + "read_ratio=" + std::to_string(m.read_ratio()) + " exceeds 3.5");
}
} // namespace

int main() {
    try {
        check_gate();
        const auto small = measure(51200);
        const auto large = measure(204800);
        std::cout << std::setprecision(9) << "{\"write_ratio_51200\":" << small.write_ratio()
                  << ",\"write_ratio_204800\":" << large.write_ratio()
                  << ",\"read_ratio_51200\":" << small.read_ratio()
                  << ",\"read_ratio_204800\":" << large.read_ratio()
                  << ",\"write_scale_growth\":" << large.write / small.write << "}" << std::endl;
        std::cerr << "medians (seconds): N=51200 write=" << small.write
                  << " raw_write=" << small.raw_write << " read=" << small.read
                  << " raw_read=" << small.raw_read << "; N=204800 write=" << large.write
                  << " raw_write=" << large.raw_write << " read=" << large.read
                  << " raw_read=" << large.raw_read << '\n';
        check_measurement(small);
        check_measurement(large);
    } catch (const std::exception& error) {
        std::cerr << "FAIL iopg_results_ratio: " << error.what() << '\n';
        return 1;
    }
}
