#include "chipcae/io/vtkhdf_results_reader.hpp"

#include <stdexcept>
#include <utility>

#ifdef CHIPCAE_ENABLE_HDF5
#include "chipcae/io/detail/hdf5.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <unordered_set>

namespace {
using chipcae::hdf_detail::check;
using chipcae::hdf_detail::H5;
using chipcae::io::ResultsPartition;

// ResultsWriter uses scalar, fixed-width, null-padded ASCII Type attributes.
template <std::size_t N>
void validate_type(hid_t group, const char (&expected)[N]) {
    H5 attribute(H5Aopen(group, "Type", H5P_DEFAULT), H5Aclose);
    H5 type(H5Aget_type(attribute), H5Tclose);
    H5 space(H5Aget_space(attribute), H5Sclose);
    if (H5Sget_simple_extent_type(space) != H5S_SCALAR || H5Tget_class(type) != H5T_STRING ||
        H5Tis_variable_str(type) != 0 || H5Tget_size(type) != N)
        throw std::runtime_error("invalid VTKHDF Type metadata");
    std::array<char, N> value{};
    check(H5Aread(attribute, type, value.data()));
    if (!std::equal(value.begin(), value.end(), expected))
        throw std::runtime_error("unexpected VTKHDF Type");
}

void validate_version(hid_t group) {
    try {
        H5 attribute(H5Aopen(group, "Version", H5P_DEFAULT), H5Aclose);
        H5 type(H5Aget_type(attribute), H5Tclose);
        H5 space(H5Aget_space(attribute), H5Sclose);
        if (H5Tget_class(type) != H5T_INTEGER || H5Sget_simple_extent_ndims(space) != 1)
            throw std::runtime_error("expected an integer pair");
        hsize_t count = 0;
        check(H5Sget_simple_extent_dims(space, &count, nullptr));
        if (count != 2)
            throw std::runtime_error("expected two components");
        std::array<int, 2> version{};
        check(H5Aread(attribute, H5T_NATIVE_INT, version.data()));
        if (version != std::array<int, 2>{2, 8})
            throw std::runtime_error("only ResultsWriter version 2.8 is supported");
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(std::string("invalid or unsupported VTKHDF Version: ") +
                                 error.what());
    }
}

std::vector<std::string> dataset_names(hid_t hex) {
    std::vector<std::string> result;
    for (const auto* group_name : {"PointData", "CellData"}) {
        H5 group(H5Gopen2(hex, group_name, H5P_DEFAULT), H5Gclose);
        H5G_info_t info{};
        check(H5Gget_info(group, &info));
        std::vector<std::string> names;
        for (hsize_t i = 0; i < info.nlinks; ++i) {
            const auto length = H5Lget_name_by_idx(
                group, ".", H5_INDEX_NAME, H5_ITER_INC, i, nullptr, 0, H5P_DEFAULT);
            if (length < 0 ||
                static_cast<unsigned long long>(length) >= std::numeric_limits<std::size_t>::max())
                throw std::runtime_error("cannot enumerate VTKHDF fields");
            std::string name(static_cast<std::size_t>(length) + 1, '\0');
            if (H5Lget_name_by_idx(group,
                                   ".",
                                   H5_INDEX_NAME,
                                   H5_ITER_INC,
                                   i,
                                   name.data(),
                                   name.size(),
                                   H5P_DEFAULT) < 0)
                throw std::runtime_error("cannot read VTKHDF field name");
            name.resize(static_cast<std::size_t>(length));
            H5 object(H5Oopen(group, name.c_str(), H5P_DEFAULT), H5Oclose);
            if (H5Iget_type(object) == H5I_DATASET)
                names.push_back(std::move(name));
        }
        std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) {
            return std::lexicographical_compare(
                a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
                    return x < y;
                });
        });
        result.insert(result.end(), names.begin(), names.end());
    }
    return result;
}

// Read into the final member only after checking shape, tuple count and allocation bounds.
// Connectivity is rank one with eight consecutive indices per hex.
template <class T>
void read_dataset(hid_t hex,
                  const std::string& name,
                  std::vector<T>& values,
                  hsize_t components,
                  std::optional<std::size_t> tuples = std::nullopt,
                  hsize_t stride = 1) {
    try {
        H5 dataset(H5Dopen2(hex, name.c_str(), H5P_DEFAULT), H5Dclose);
        H5 space(H5Dget_space(dataset), H5Sclose);
        const int rank = H5Sget_simple_extent_ndims(space);
        if (rank != (components == 1 ? 1 : 2))
            throw std::runtime_error("invalid rank");
        std::array<hsize_t, 2> dims{};
        check(H5Sget_simple_extent_dims(space, dims.data(), nullptr));
        if ((components != 1 && dims[1] != components) || dims[0] % stride != 0 ||
            (tuples && dims[0] / stride != *tuples))
            throw std::runtime_error("invalid components or tuple count");
        if (dims[0] > std::numeric_limits<std::size_t>::max() / sizeof(T) / components ||
            dims[0] > values.max_size() / components)
            throw std::runtime_error("allocation size overflow");
        values.resize(static_cast<std::size_t>(dims[0]) * static_cast<std::size_t>(components));
        if (!values.empty())
            check(H5Dread(dataset,
                          chipcae::hdf_detail::native<T>(),
                          H5S_ALL,
                          H5S_ALL,
                          H5P_DEFAULT,
                          values.data()));
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(name + ": " + error.what());
    }
}

template <class T>
struct Field {
    const char* name;
    std::vector<T> ResultsPartition::* member;
    bool point = false;
    hsize_t components = 1;
};
constexpr Field<double> real_fields[] = {
    {"T", &ResultsPartition::T, true},
    {"U", &ResultsPartition::U, true, 3},
    {"volume", &ResultsPartition::volume},
    {"copper_fraction", &ResultsPartition::copper_fraction},
    {"conductivity_diag", &ResultsPartition::conductivity_diag, false, 3}};
constexpr Field<std::int32_t> int_fields[] = {{"layer_id", &ResultsPartition::layer_id},
                                              {"material_id", &ResultsPartition::material_id},
                                              {"cell_kind", &ResultsPartition::cell_kind}};
constexpr Field<chipcae::Index> index_fields[] = {{"elem_gid", &ResultsPartition::elem_gid}};

template <class T, std::size_t N>
bool read_field(hid_t hex,
                const std::string& name,
                ResultsPartition& result,
                const Field<T> (&fields)[N]) {
    for (const auto& field : fields) {
        if (name == field.name) {
            read_dataset(hex,
                         std::string(field.point ? "PointData/" : "CellData/") + name,
                         result.*field.member,
                         field.components,
                         field.point ? result.points.size() / 3 : result.hex.size() / 8);
            return true;
        }
    }
    return false;
}

} // namespace
#endif

namespace chipcae::io {
ResultsReader::ResultsReader(std::filesystem::path step_file) : step_file_(std::move(step_file)) {
#ifdef CHIPCAE_ENABLE_HDF5
    try {
        H5 file(H5Fopen(step_file_.string().c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
        H5 root(H5Gopen2(file, "/VTKHDF", H5P_DEFAULT), H5Gclose);
        validate_type(root, "PartitionedDataSetCollection");
        validate_version(root);
        H5 hex(H5Gopen2(root, "hex", H5P_DEFAULT), H5Gclose);
        validate_type(hex, "UnstructuredGrid");
        validate_version(hex);
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(step_file_.string() + ": " + error.what());
    }
#else
    throw std::runtime_error(step_file_.string() + ": ResultsReader requires HDF5 support");
#endif
}

std::vector<std::string> ResultsReader::field_names() const {
#ifdef CHIPCAE_ENABLE_HDF5
    H5 file(H5Fopen(step_file_.string().c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    H5 hex(H5Gopen2(file, "/VTKHDF/hex", H5P_DEFAULT), H5Gclose);
    return dataset_names(hex);
#else
    throw std::runtime_error("ResultsReader::field_names requires HDF5 support");
#endif
}

ResultsPartition ResultsReader::read_hex(const std::vector<std::string>& fields) const {
#ifdef CHIPCAE_ENABLE_HDF5
    H5 file(H5Fopen(step_file_.string().c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    H5 hex(H5Gopen2(file, "/VTKHDF/hex", H5P_DEFAULT), H5Gclose);
    ResultsPartition result;
    result.offsets.clear();
    result.face_off.clear();
    result.poly_off.clear();
    read_dataset(hex, "Points", result.points, 3);
    read_dataset(hex, "Connectivity", result.hex, 1, std::nullopt, 8);
    std::unordered_set<std::string> seen;
    for (const auto& name : fields) {
        if (!seen.insert(name).second)
            continue;
        if (!read_field(hex, name, result, real_fields) &&
            !read_field(hex, name, result, int_fields) &&
            !read_field(hex, name, result, index_fields))
            throw std::runtime_error("unsupported or missing ResultsPartition field: " + name);
    }
    return result;
#else
    (void)fields;
    throw std::runtime_error("ResultsReader::read_hex requires HDF5 support");
#endif
}
// Test-first placeholders: acceptance assertions remain red until cut reading is implemented.
std::vector<std::string> ResultsReader::cut_field_names() const {
    return {};
}

ResultsPartition ResultsReader::read_cut(const std::vector<std::string>& fields) const {
    (void)fields;
    return {};
}
} // namespace chipcae::io
