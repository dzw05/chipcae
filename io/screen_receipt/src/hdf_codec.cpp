#include "package.hpp"

#include <charconv>
#include <chipcae/io/detail/hdf5.hpp>
namespace chipcae::io::screen_receipt {
void Tables::exact(const std::string& n, long double value) {
    char text[96] = {};
    require(std::isfinite(value) && snprintf(text, sizeof text, "%La", value) < 96,
            "hex conversion");
    add("/exact" + n, "hex", text, sizeof text, 1);
}
namespace {
using hdf_detail::check;
using hdf_detail::H5;
void done(H5& h) {
    check(h.close(h.id));
    h.id = -1;
}
hid_t numeric(const std::string& type) {
    if (type == "f8")
        return H5T_IEEE_F64LE;
    if (type == "i8")
        return H5T_STD_I64LE;
    if (type == "u1")
        return H5T_STD_U8LE;
    return -1;
}
void string_type(H5& t, std::size_t length, bool utf8) {
    check(H5Tset_size(t, length));
    check(H5Tset_strpad(t, H5T_STR_NULLPAD));
    if (utf8)
        check(H5Tset_cset(t, H5T_CSET_UTF8));
}
Dims dimensions(hid_t space) {
    int rank = H5Sget_simple_extent_ndims(space);
    require(rank >= 0 && rank <= 2 &&
                H5Sget_simple_extent_type(space) == (rank ? H5S_SIMPLE : H5S_SCALAR),
            "invalid dataspace");
    hsize_t dims[2] = {};
    check(H5Sget_simple_extent_dims(space, dims, nullptr));
    return Dims(dims, dims + rank);
}
void attributes(hid_t group, const Json& attrs, bool field, bool write) {
    for (const auto& member : attrs.object_range()) {
        const auto& key = member.key();
        const auto& value = member.value();
        auto s = value.as<std::string>();
        require(!s.empty() && s.find('\0') == s.npos, "empty or embedded NUL attribute");
        H5 type(H5Tcopy(H5T_C_S1), H5Tclose);
        string_type(type, s.size() + 1, key != "Type");
        H5 scalar(H5Screate(H5S_SCALAR), H5Sclose);
        H5 attr(write ? H5Acreate2(group, key.c_str(), type, scalar, H5P_DEFAULT, H5P_DEFAULT)
                      : H5Aopen(group, key.c_str(), H5P_DEFAULT),
                H5Aclose);
        if (write)
            check(H5Awrite(attr, type, s.c_str()));
        else {
            H5 actual(H5Aget_type(attr), H5Tclose), space(H5Aget_space(attr), H5Sclose);
            require(H5Tequal(type, actual) > 0 && dimensions(space).empty(),
                    "attribute type or shape");
            std::string bytes(s.size() + 1, 0);
            check(H5Aread(attr, type, bytes.data()));
            require(bytes == s + '\0', "binding attribute " + key);
            done(space);
            done(actual);
        }
        done(attr);
        done(scalar);
        done(type);
    }
    if (field) {
        hsize_t two = 2;
        H5 dims(H5Screate_simple(1, &two, nullptr), H5Sclose);
        H5 attr(write ? H5Acreate2(group, "Version", H5T_STD_I32LE, dims, H5P_DEFAULT, H5P_DEFAULT)
                      : H5Aopen(group, "Version", H5P_DEFAULT),
                H5Aclose);
        int values[2] = {2, 8};
        if (write)
            check(H5Awrite(attr, H5T_NATIVE_INT, values));
        else {
            H5 actual(H5Aget_type(attr), H5Tclose), space(H5Aget_space(attr), H5Sclose);
            require(H5Tequal(actual, H5T_STD_I32LE) > 0 && dimensions(space) == Dims{2},
                    "version type or shape");
            check(H5Aread(attr, H5T_NATIVE_INT, values));
            require(values[0] == 2 && values[1] == 8, "version");
            done(space);
            done(actual);
        }
        done(attr);
        done(dims);
    }
}
void transfer(hid_t dataset, hid_t type, hid_t space, const Array& a, char* output) {
    auto step = [&](hid_t mem, std::size_t offset) {
        if (output)
            check(H5Dread(dataset, type, mem, space, H5P_DEFAULT, output + offset));
        else
            check(H5Dwrite(dataset, type, mem, space, H5P_DEFAULT, a.bytes.data() + offset));
    };
    if (a.shape.empty()) {
        step(H5S_ALL, 0);
        return;
    }
    auto cols = a.shape.size() == 2 ? a.shape.back() : 1;
    auto stride = cols * a.width();
    require(stride && stride <= Limits{}.block_bytes, "row too wide");
    for (std::size_t row = 0; row < a.shape[0];) {
        auto count = std::min(a.shape[0] - row, Limits{}.block_bytes / stride);
        hsize_t start[] = {row, 0}, extent[] = {count, cols};
        check(H5Sselect_hyperslab(space, H5S_SELECT_SET, start, nullptr, extent, nullptr));
        H5 memory(H5Screate_simple(static_cast<int>(a.shape.size()), extent, nullptr), H5Sclose);
        step(memory, row * stride);
        done(memory);
        row += count;
    }
}
void group_create(hid_t file, const std::string& p) {
    H5 g(H5Gcreate2(file, p.c_str(), H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT), H5Gclose);
    done(g);
}
struct Reader {
    Tables& tables;
    bool field;
    Json attrs;
    std::set<std::string> groups;
    std::size_t remaining = 1ULL << 30;
    void dataset(hid_t parent, const std::string& name, const std::string& path) {
        H5 ds(H5Dopen2(parent, name.c_str(), H5P_DEFAULT), H5Dclose);
        H5 props(H5Dget_create_plist(ds), H5Pclose), space(H5Dget_space(ds), H5Sclose),
            type(H5Dget_type(ds), H5Tclose);
        auto layout = H5Pget_layout(props);
        require((layout == H5D_CONTIGUOUS || layout == H5D_CHUNKED || layout == H5D_COMPACT) &&
                    H5Pget_external_count(props) == 0 && H5Pget_nfilters(props) == 0 &&
                    H5Tcommitted(type) == 0,
                "unsupported storage");
        auto shape = dimensions(space);
        std::string kind;
        for (auto k : {"i8", "f8", "u1"})
            if (H5Tequal(type, numeric(k)) > 0)
                kind = k;
        auto width = H5Tget_size(type);
        if (kind.empty()) {
            bool exact = path.starts_with("/exact/");
            require((exact && width == 96 && !shape.empty()) ||
                        ((path == "/struct/order" || path == "/struct/mg") && width > 0 &&
                         width <= Limits{}.json_bytes && shape.empty()),
                    "invalid string dataset " + path);
            H5 want(H5Tcopy(H5T_C_S1), H5Tclose);
            string_type(want, width, !exact);
            require(H5Tequal(type, want) > 0, "string encoding");
            done(want);
            kind = exact ? "hex" : "json";
        } else
            require(!shape.empty(), "scalar numeric");
        std::size_t size = width;
        for (auto n : shape) {
            require(n <= remaining / std::max(std::size_t(1), size), "dataset size overflow");
            size *= n;
        }
        require(size <= remaining, "dataset byte budget");
        if (layout == H5D_CHUNKED) {
            hsize_t chunk[2]{};
            require(!shape.empty() &&
                        H5Pget_chunk(props, 2, chunk) == static_cast<int>(shape.size()),
                    "chunk rank");
            std::size_t n_chunks = 1, chunk_bytes = width;
            for (std::size_t d = 0; d < shape.size(); ++d) {
                require(chunk[d] > 0 && chunk[d] <= Limits{}.block_bytes / chunk_bytes,
                        "chunk byte limit");
                chunk_bytes *= chunk[d];
                n_chunks *= shape[d] / chunk[d] + (shape[d] % chunk[d] != 0);
            }
            // HDF5 stores whole chunks even for the partial last slab. With
            // filters disabled, verify allocation independently of logical size.
            require(n_chunks <= std::numeric_limits<std::size_t>::max() / chunk_bytes &&
                        H5Dget_storage_size(ds) == n_chunks * chunk_bytes,
                    "missing dataset chunks");
        } else
            require(size == H5Dget_storage_size(ds), "invalid storage length");
        remaining -= size;
        auto& a = tables[path];
        a = {kind, shape, std::string(size, 0)};
        transfer(ds, type, space, a, a.bytes.data());
        if (kind == "f8")
            for (std::size_t i = 0; i < a.size(); ++i)
                require(std::isfinite(a.real(i)), "nonfinite " + path);
        done(type);
        done(space);
        done(props);
        done(ds);
    }
    void walk(hid_t group, const std::string& prefix) {
        require(groups.size() < 64 && prefix.size() < 256, "excess groups");
        groups.insert(prefix);
        if (prefix == (field ? "/VTKHDF" : ""))
            attributes(group, attrs, field, false);
        H5G_info_t g{};
        check(H5Gget_info(group, &g));
        require(g.nlinks <= 512, "excess links");
        for (hsize_t i = 0; i < g.nlinks; ++i) {
            char buf[128];
            auto len = H5Lget_name_by_idx(
                group, ".", H5_INDEX_NAME, H5_ITER_INC, i, buf, sizeof buf, H5P_DEFAULT);
            require(len > 0 && static_cast<std::size_t>(len) < sizeof buf, "invalid object name");
            std::string path = prefix + "/" + buf;
            H5L_info_t link{};
            check(H5Lget_info(group, buf, &link, H5P_DEFAULT));
            require(link.type == H5L_TYPE_HARD, "nonlocal link");
#if H5_VERSION_GE(1, 12, 0)
            H5O_info2_t info{};
            check(H5Oget_info_by_name3(
                group, buf, &info, H5O_INFO_BASIC | H5O_INFO_NUM_ATTRS, H5P_DEFAULT));
#else
            H5O_info_t info{};
            check(H5Oget_info_by_name(group, buf, &info, H5P_DEFAULT));
#endif
            require(info.rc == 1 &&
                        info.num_attrs == (field && path == "/VTKHDF" ? attrs.size() + 1 : 0),
                    "alias or extra attributes");
            require(path.starts_with("/VTKHDF/") == field || (field && path == "/VTKHDF"),
                    "wrong attachment");
            if (info.type == H5O_TYPE_GROUP) {
                H5 child(H5Gopen2(group, buf, H5P_DEFAULT), H5Gclose);
                walk(child, path);
                done(child);
            } else {
                require(info.type == H5O_TYPE_DATASET, "unexpected object");
                dataset(group, buf, path);
            }
        }
    }
};
std::set<std::string> parents(bool field, const Tables& data) {
    std::set<std::string> out{""};
    for (auto& [p, a] : data) {
        if (p.starts_with("/VTKHDF/") != field)
            continue;
        for (auto i = p.find('/', 1); i != p.npos; i = p.find('/', i + 1))
            out.insert(p.substr(0, i));
    }
    if (data.contains("/struct/mg") && !field)
        out.insert("/struct/mg_arrays");
    return out;
}
} // namespace
void write_hdf(const fs::path& path, bool field, const Json& binding, const Tables& data) {
    H5 file(H5Fcreate(path.c_str(), H5F_ACC_EXCL, H5P_DEFAULT, H5P_DEFAULT), H5Fclose);
    for (auto& p : parents(field, data))
        if (!p.empty())
            group_create(file, p);
    H5 root(H5Gopen2(file, field ? "/VTKHDF" : "/", H5P_DEFAULT), H5Gclose);
    auto attrs = binding;
    attrs[field ? "Type" : "schema"] = field ? "UnstructuredGrid" : "screen-audit/1";
    attributes(root, attrs, field, true);
    done(root);
    for (auto& [p, a] : data) {
        if (p.starts_with("/VTKHDF/") != field)
            continue;
        H5 type(H5Tcopy(numeric(a.type) < 0 ? H5T_C_S1 : numeric(a.type)), H5Tclose);
        if (numeric(a.type) < 0)
            string_type(type, a.width(), a.type == "json");
        std::vector<hsize_t> dims(a.shape.begin(), a.shape.end());
        H5 space(dims.empty()
                     ? H5Screate(H5S_SCALAR)
                     : H5Screate_simple(static_cast<int>(dims.size()), dims.data(), nullptr),
                 H5Sclose);
        H5 ds(H5Dcreate2(file, p.c_str(), type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT),
              H5Dclose);
        transfer(ds, type, space, a, nullptr);
        done(ds);
        done(space);
        done(type);
    }
    check(H5Fflush(file, H5F_SCOPE_GLOBAL));
    done(file);
}
void read_hdf(const fs::path& path, bool field, const Json& binding, Tables& tables) {
    hdf_detail::ErrorSilencer quiet;
    H5 file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose),
        root(H5Gopen2(file, "/", H5P_DEFAULT), H5Gclose);
    Reader reader{tables, field, binding, {}};
    reader.attrs[field ? "Type" : "schema"] = field ? "UnstructuredGrid" : "screen-audit/1";
    require(H5Aget_num_attrs(root) == (field ? 0 : static_cast<int>(reader.attrs.size())),
            "root attributes");
    reader.walk(root, "");
    require(reader.groups == parents(field, tables), "unexpected or missing group");
    done(root);
    done(file);
}
} // namespace chipcae::io::screen_receipt
