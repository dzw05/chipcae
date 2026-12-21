#include <algorithm>
#include <chipcae/io/file_sha256.hpp>
#include <cstdint>
#include <filesystem>
#include <hdf5.h>
#include <iostream>
#include <jsoncons/json.hpp>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using Json = jsoncons::ojson;
Json receipt_under_test(const Json& request);

namespace {
void checked(herr_t value) {
    if (value < 0)
        throw std::runtime_error("fixture HDF5 operation failed");
}

// Independent fixture materializer, never used to validate production output.
void materialize(const Json& request) {
    const auto file = H5Fcreate(
        request.at("path").as<std::string>().c_str(), H5F_ACC_EXCL, H5P_DEFAULT, H5P_DEFAULT);
    if (file < 0)
        throw std::runtime_error("fixture H5Fcreate failed");
    for (const auto& item : request.at("datasets").array_range()) {
        const auto shape = item.at("shape").as<std::vector<hsize_t>>();
        const auto space = H5Screate_simple(static_cast<int>(shape.size()), shape.data(), nullptr);
        const auto properties = H5Pcreate(H5P_LINK_CREATE);
        checked(H5Pset_create_intermediate_group(properties, 1));
        const auto dtype = item.at("dtype").as<std::string>();
        const hid_t disk = dtype == "f8"   ? H5T_IEEE_F64LE
                           : dtype == "u1" ? H5T_STD_U8LE
                                           : H5T_STD_I64LE;
        const auto dataset = H5Dcreate2(file,
                                        item.at("path").as<std::string>().c_str(),
                                        disk,
                                        space,
                                        properties,
                                        H5P_DEFAULT,
                                        H5P_DEFAULT);
        if (dataset < 0)
            throw std::runtime_error("fixture H5Dcreate failed");
        if (dtype == "f8") {
            const auto values = item.at("data").as<std::vector<double>>();
            checked(
                H5Dwrite(dataset, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()));
        } else if (dtype == "u1") {
            const auto values = item.at("data").as<std::vector<std::uint8_t>>();
            checked(
                H5Dwrite(dataset, H5T_NATIVE_UINT8, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()));
        } else {
            const auto values = item.at("data").as<std::vector<std::int64_t>>();
            checked(
                H5Dwrite(dataset, H5T_NATIVE_INT64, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()));
        }
        checked(H5Dclose(dataset));
        checked(H5Pclose(properties));
        checked(H5Sclose(space));
    }
    checked(H5Fflush(file, H5F_SCOPE_GLOBAL));
    checked(H5Fclose(file));
}
// Deliberately corrupt an existing valid package, independently of the codec.
void edit_fixture(const Json& request) {
    const auto file =
        H5Fopen(request.at("path").as<std::string>().c_str(), H5F_ACC_RDWR, H5P_DEFAULT);
    if (file < 0)
        throw std::runtime_error("fixture H5Fopen failed");
    const auto path = request.at("dataset").as<std::string>();
    const auto edit = request.at("edit").as<std::string>();
    if (edit == "delete") {
        // Missing optional /exact is not a meaningful mutation: require its presence.
        if (H5Lexists(file, path.c_str(), H5P_DEFAULT) <= 0)
            throw std::runtime_error("mutation requires existing object: " + path);
        checked(H5Ldelete(file, path.c_str(), H5P_DEFAULT));
    } else if (edit == "soft-link" || edit == "external-link" || edit == "hard-link") {
        const auto original = path + "_original";
        checked(H5Lmove(file, path.c_str(), file, original.c_str(), H5P_DEFAULT, H5P_DEFAULT));
        if (edit == "soft-link")
            checked(H5Lcreate_soft(original.c_str(), file, path.c_str(), H5P_DEFAULT, H5P_DEFAULT));
        else if (edit == "hard-link")
            checked(H5Lcreate_hard(
                file, original.c_str(), file, path.c_str(), H5P_DEFAULT, H5P_DEFAULT));
        else
            checked(H5Lcreate_external(
                "external.h5", original.c_str(), file, path.c_str(), H5P_DEFAULT, H5P_DEFAULT));
    } else {
        std::vector<hsize_t> shape{1};
        std::vector<double> values{1.};
        hid_t dtype = H5Tcopy(H5T_IEEE_F64LE);
        if (edit != "add") {
            const auto dataset = H5Dopen2(file, path.c_str(), H5P_DEFAULT);
            if (dataset < 0)
                throw std::runtime_error("mutation requires dataset: " + path);
            const auto space = H5Dget_space(dataset);
            const auto rank = H5Sget_simple_extent_ndims(space);
            if (rank < 0)
                throw std::runtime_error("fixture dataset rank failed");
            shape.resize(static_cast<std::size_t>(rank));
            checked(H5Sget_simple_extent_dims(space, shape.data(), nullptr));
            const auto count = H5Sget_simple_extent_npoints(space);
            if (count <= 0 || count > 10000000)
                throw std::runtime_error("fixture dataset size invalid");
            values.resize(static_cast<std::size_t>(count));
            checked(
                H5Dread(dataset, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()));
            checked(H5Tclose(dtype));
            // H5Dget_type can return a read-only type. Mutate an owned transient copy.
            const auto original_type = H5Dget_type(dataset);
            dtype = H5Tcopy(original_type);
            checked(H5Tclose(original_type));
            checked(H5Sclose(space));
            checked(H5Dclose(dataset));
            checked(H5Ldelete(file, path.c_str(), H5P_DEFAULT));
        }
        if (edit == "increment")
            values.front() += 1.;
        else if (edit == "negative")
            values.front() = -1.;
        else if (edit == "zero")
            std::fill(values.begin(), values.end(), 0.);
        else if (edit == "out-of-range")
            values.front() = 9007199254740991.;
        else if (edit == "duplicate") {
            if (values.size() < 2)
                throw std::runtime_error("mutation needs two entries");
            values[1] = values[0];
        } else if (edit == "reverse")
            std::reverse(values.begin(), values.end());
        else if (edit == "big-endian")
            checked(H5Tset_order(dtype, H5T_ORDER_BE));
        else if (edit == "flatten")
            shape = {static_cast<hsize_t>(values.size())};
        else if (edit == "shorten") {
            if (shape.empty() || shape[0] < 2)
                throw std::runtime_error("cannot shorten shape");
            --shape[0];
        } else if (edit == "scalar")
            shape.clear();
        else if (edit == "huge")
            shape = {hsize_t{1} << 32, hsize_t{1} << 32};
        const auto space =
            shape.empty() ? H5Screate(H5S_SCALAR)
                          : H5Screate_simple(static_cast<int>(shape.size()), shape.data(), nullptr);
        const auto properties = H5Pcreate(H5P_DATASET_CREATE);
        if (edit == "rechunk") {
            const hsize_t chunk = 7;
            checked(H5Pset_chunk(properties, 1, &chunk));
        }
        if (edit == "virtual")
            checked(H5Pset_virtual(properties, space, "external.h5", "/values", space));
        if (edit == "external-storage")
            checked(H5Pset_external(properties, "external.raw", 0, H5F_UNLIMITED));
        const auto dataset =
            H5Dcreate2(file, path.c_str(), dtype, space, H5P_DEFAULT, properties, H5P_DEFAULT);
        if (dataset < 0)
            throw std::runtime_error("fixture corrupt dataset create failed");
        if (edit == "big-endian") {
            const auto stored_type = H5Dget_type(dataset);
            const auto order = H5Tget_order(stored_type);
            checked(H5Tclose(stored_type));
            if (order != H5T_ORDER_BE)
                throw std::runtime_error("fixture did not store big-endian data");
        }
        if (edit != "huge" && edit != "virtual" && edit != "external-storage")
            checked(
                H5Dwrite(dataset, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()));
        checked(H5Dclose(dataset));
        checked(H5Pclose(properties));
        checked(H5Sclose(space));
        checked(H5Tclose(dtype));
    }
    checked(H5Fflush(file, H5F_SCOPE_GLOBAL));
    checked(H5Fclose(file));
}
} // namespace

int main() {
    try {
        Json request;
        std::cin >> request;
        if (request.at("operation") == "fixture_hdf5") {
            materialize(request);
            const auto hash = chipcae::io::file_sha256(request.at("path").as<std::string>());
            if (!hash)
                throw std::runtime_error("fixture file hash failed");
            std::cout << Json{jsoncons::json_object_arg,
                              {{"sha256", hash->hex}, {"bytes", hash->bytes}}}
                      << '\n';
        } else if (request.at("operation") == "fixture_edit_hdf5") {
            edit_fixture(request);
            std::cout << Json{jsoncons::json_object_arg, {{"edited", true}}} << '\n';
        } else {
            std::cout << receipt_under_test(request) << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "test driver failure: " << error.what() << '\n';
        return 2;
    }
}
