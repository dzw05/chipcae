#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"
#include "sha256_stream.hpp"

#include <algorithm>
#include <bit>
#include <hdf5.h>
#include <limits>
#include <map>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
namespace {
struct Dataset {
    hid_t id = -1;
    std::size_t size = 0, width = 0, written = 0;
    LogicalArrayV1 logical;
    Dataset() = default;
    Dataset(const Dataset&) = delete;
    Dataset& operator=(const Dataset&) = delete;
    Dataset(Dataset&& other) noexcept
        : id(other.id), size(other.size), width(other.width), written(other.written),
          logical(std::move(other.logical)) {
        other.id = -1;
    }
    ~Dataset() {
        if (id >= 0)
            H5Dclose(id);
    }
};
class Hdf5Sink final : public AuditSinkV1 {
    hid_t file;
    std::size_t chunk;
    bool failed = false, finished = false;
    std::map<std::string, Dataset> datasets;
    std::map<std::string, LogicalArrayV1> metadata;
    Error fail(std::string reason) {
        failed = true;
        return {"hdf5", std::move(reason)};
    }

public:
    Hdf5Sink(hid_t f, std::size_t c) : file(f), chunk(c) {}
    ~Hdf5Sink() override {
        datasets.clear();
        H5Fclose(file);
    }
    Error begin(const std::string& path,
                const std::string& dtype,
                std::span<const std::size_t> shape) override {
        if (failed || finished)
            return fail("sink no longer writable");
        if (path.find('\0') != std::string::npos || path.size() < 2 || path[0] != '/' ||
            path.find("..") != std::string::npos || path.find("//") != std::string::npos ||
            datasets.contains(path))
            return fail("invalid or duplicate logical name");
        hid_t type = -1;
        std::size_t width = 0;
        if (dtype == "f8") {
            type = H5T_IEEE_F64LE;
            width = 8;
        } else if (dtype == "i8") {
            type = H5T_STD_I64LE;
            width = 8;
        } else if (dtype == "u1") {
            type = H5T_STD_U8LE;
            width = 1;
        } else if (dtype == "ascii96") {
            type = H5Tcopy(H5T_C_S1);
            width = 96;
            if (type < 0 || H5Tset_size(type, 96) < 0 || H5Tset_strpad(type, H5T_STR_NULLPAD) < 0) {
                if (type >= 0)
                    H5Tclose(type);
                return fail("exact type setup");
            }
        } else
            return fail("unsupported dtype");
        std::size_t count = 1;
        std::vector<hsize_t> dims;
        for (auto d : shape) {
            if (!d || count > std::numeric_limits<std::size_t>::max() / d / width)
                return fail("shape overflow or empty dimension");
            count *= d;
            dims.push_back(d);
        }
        if (dims.empty())
            return fail("missing rank");
        auto chunks = dims;
        std::size_t product = 1;
        for (std::size_t a = chunks.size(); a-- > 0;) {
            chunks[a] = std::min<hsize_t>(chunks[a], std::max<std::size_t>(1, chunk / product));
            product *= static_cast<std::size_t>(chunks[a]);
        }
        auto space = H5Screate_simple(static_cast<int>(dims.size()), dims.data(), nullptr);
        auto dcpl = H5Pcreate(H5P_DATASET_CREATE), lcpl = H5Pcreate(H5P_LINK_CREATE);
        bool ok = space >= 0 && dcpl >= 0 && lcpl >= 0 &&
                  H5Pset_chunk(dcpl, static_cast<int>(chunks.size()), chunks.data()) >= 0 &&
                  H5Pset_create_intermediate_group(lcpl, 1) >= 0;
        auto ds = ok ? H5Dcreate2(file, path.c_str(), type, space, lcpl, dcpl, H5P_DEFAULT) : -1;
        if (dtype == "ascii96")
            H5Tclose(type);
        if (space >= 0)
            H5Sclose(space);
        if (dcpl >= 0)
            H5Pclose(dcpl);
        if (lcpl >= 0)
            H5Pclose(lcpl);
        if (ds < 0)
            return fail("dataset creation failed");
        Dataset entry;
        entry.id = ds;
        entry.size = count;
        entry.width = width;
        entry.logical = {path, dtype, std::vector<std::size_t>(shape.begin(), shape.end()), {}};
        datasets.emplace(path, std::move(entry));
        return {};
    }
    Error
    write(const std::string& path, std::size_t offset, std::span<const std::byte> bytes) override {
        if (failed || finished)
            return fail("sink no longer writable");
        auto it = datasets.find(path);
        if (it == datasets.end())
            return fail("unknown logical name");
        auto& d = it->second;
        if (offset != d.written || bytes.size() % d.width ||
            bytes.size() / d.width > d.size - offset)
            return fail("nonsequential or truncated slab");
        // Explicit little endian byte payload, independent of host representation.
        auto type = H5Dget_type(d.id);
        auto space = H5Dget_space(d.id);
        const auto& shape = d.logical.shape;
        std::vector<hsize_t> coords(shape.size());
        std::size_t done = 0, items = bytes.size() / d.width;
        while (done < items) {
            std::size_t linear = offset + done;
            for (std::size_t a = shape.size(); a-- > 0;) {
                coords[a] = linear % shape[a];
                linear /= shape[a];
            }
            std::size_t run =
                std::min(items - done, shape.back() - static_cast<std::size_t>(coords.back()));
            std::vector<hsize_t> extent(shape.size(), 1);
            extent.back() = run;
            hsize_t size = run;
            auto mem = H5Screate_simple(1, &size, nullptr);
            bool ok =
                mem >= 0 &&
                H5Sselect_hyperslab(
                    space, H5S_SELECT_SET, coords.data(), nullptr, extent.data(), nullptr) >= 0 &&
                H5Dwrite(d.id, type, mem, space, H5P_DEFAULT, bytes.data() + done * d.width) >= 0;
            if (mem >= 0)
                H5Sclose(mem);
            if (!ok) {
                H5Tclose(type);
                H5Sclose(space);
                return fail("slab write failed; partial file retained");
            }
            done += run;
        }
        H5Tclose(type);
        H5Sclose(space);
        d.written += items;
        return {};
    }
    Error text(const std::string& path, const std::string& value) override {
        if (failed || finished || path.empty() || path[0] != '/' ||
            path.find('\0') != std::string::npos || path.find("..") != std::string::npos ||
            datasets.contains(path) || metadata.contains(path) ||
            value.find('\0') != std::string::npos)
            return fail("invalid or duplicate metadata");
        auto space = H5Screate(H5S_SCALAR), type = H5Tcopy(H5T_C_S1),
             lcpl = H5Pcreate(H5P_LINK_CREATE);
        bool ok = space >= 0 && type >= 0 && lcpl >= 0 && H5Tset_size(type, H5T_VARIABLE) >= 0 &&
                  H5Tset_cset(type, H5T_CSET_UTF8) >= 0 &&
                  H5Pset_create_intermediate_group(lcpl, 1) >= 0;
        auto ds =
            ok ? H5Dcreate2(file, path.c_str(), type, space, lcpl, H5P_DEFAULT, H5P_DEFAULT) : -1;
        const char* ptr = value.c_str();
        ok = ds >= 0 && H5Dwrite(ds, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, &ptr) >= 0;
        if (ds >= 0)
            H5Dclose(ds);
        if (lcpl >= 0)
            H5Pclose(lcpl);
        if (type >= 0)
            H5Tclose(type);
        if (space >= 0)
            H5Sclose(space);
        if (!ok)
            return fail("metadata write failed");
        std::string digest;
        auto error = digest_bytes(std::as_bytes(std::span(value.data(), value.size())), digest);
        if (error)
            return fail(error.reason);
        metadata.emplace(path, LogicalArrayV1{path, "utf8", {}, digest});
        return {};
    }
    Error finish(std::vector<LogicalArrayV1>& arrays) override {
        if (failed || finished || datasets.empty())
            return fail("incomplete or finalized sink");
        std::vector<LogicalArrayV1> collected;
        for (auto& [path, d] : datasets) {
            (void)path;
            if (d.written != d.size)
                return fail("truncated logical array");
            chipcae::jobmgr::detail::Sha256 hash;
            bool ok = true;
            auto type = H5Dget_type(d.id), space = H5Dget_space(d.id);
            std::vector<hsize_t> coords(d.logical.shape.size());
            std::vector<std::byte> buffer(std::min(chunk, d.size) * d.width);
            for (std::size_t offset = 0; ok && offset < d.size;) {
                std::size_t linear = offset;
                for (std::size_t a = coords.size(); a-- > 0;) {
                    coords[a] = linear % d.logical.shape[a];
                    linear /= d.logical.shape[a];
                }
                auto run =
                    std::min({chunk,
                              d.size - offset,
                              d.logical.shape.back() - static_cast<std::size_t>(coords.back())});
                std::vector<hsize_t> extent(coords.size(), 1);
                extent.back() = run;
                hsize_t size = run;
                auto mem = H5Screate_simple(1, &size, nullptr);
                ok = mem >= 0 &&
                     H5Sselect_hyperslab(
                         space, H5S_SELECT_SET, coords.data(), nullptr, extent.data(), nullptr) >=
                         0 &&
                     H5Dread(d.id, type, mem, space, H5P_DEFAULT, buffer.data()) >= 0;
                if (ok)
                    hash.update(buffer.data(), run * d.width);
                if (mem >= 0)
                    H5Sclose(mem);
                offset += run;
            }
            H5Tclose(type);
            H5Sclose(space);
            if (!ok)
                return fail("logical readback digest failed");
            d.logical.sha256 = hash.hex_final();
            collected.push_back(d.logical);
        }
        for (const auto& [path, array] : metadata) {
            (void)path;
            collected.push_back(array);
        }
        std::sort(collected.begin(), collected.end(), [](const auto& a, const auto& b) {
            return a.path < b.path;
        });
        if (H5Fflush(file, H5F_SCOPE_GLOBAL) < 0)
            return fail("file flush failed");
        arrays = std::move(collected);
        finished = true;
        datasets.clear(); // release dataset handles; digests are already collected
        return {};
    }
};
} // namespace
std::unique_ptr<AuditSinkV1>
make_hdf5_sink(const std::string& path, std::size_t chunk, Error& error) {
    if (!chunk) {
        error = {"hdf5", "zero chunk"};
        return {};
    }
    H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
    auto file = H5Fcreate(path.c_str(), H5F_ACC_EXCL, H5P_DEFAULT, H5P_DEFAULT);
    if (file < 0) {
        error = {"hdf5", "exclusive file creation failed"};
        return {};
    }
    error = {};
    return std::make_unique<Hdf5Sink>(file, chunk);
}
Error digest_bytes(std::span<const std::byte> bytes, std::string& digest) {
    chipcae::jobmgr::detail::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    digest = hash.hex_final();
    return {};
}
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
