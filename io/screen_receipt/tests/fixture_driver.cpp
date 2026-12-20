#include <chipcae/io/file_sha256.hpp>
#include <cstdint>
#include <filesystem>
#include <hdf5.h>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

using Json = nlohmann::json;
Json receipt_under_test(const Json& request);

namespace {
void checked(herr_t value) {
    if (value < 0)
        throw std::runtime_error("fixture HDF5 operation failed");
}

// Independent fixture materializer, never used to validate production output.
void materialize(const Json& request) {
    const auto file = H5Fcreate(
        request.at("path").get<std::string>().c_str(), H5F_ACC_EXCL, H5P_DEFAULT, H5P_DEFAULT);
    if (file < 0)
        throw std::runtime_error("fixture H5Fcreate failed");
    for (const auto& item : request.at("datasets")) {
        const auto shape = item.at("shape").get<std::vector<hsize_t>>();
        const auto space = H5Screate_simple(static_cast<int>(shape.size()), shape.data(), nullptr);
        const auto properties = H5Pcreate(H5P_LINK_CREATE);
        checked(H5Pset_create_intermediate_group(properties, 1));
        const auto dtype = item.at("dtype").get<std::string>();
        const hid_t disk = dtype == "f8"   ? H5T_IEEE_F64LE
                           : dtype == "u1" ? H5T_STD_U8LE
                                           : H5T_STD_I64LE;
        const auto dataset = H5Dcreate2(file,
                                        item.at("path").get<std::string>().c_str(),
                                        disk,
                                        space,
                                        properties,
                                        H5P_DEFAULT,
                                        H5P_DEFAULT);
        if (dataset < 0)
            throw std::runtime_error("fixture H5Dcreate failed");
        if (dtype == "f8") {
            const auto values = item.at("data").get<std::vector<double>>();
            checked(
                H5Dwrite(dataset, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()));
        } else if (dtype == "u1") {
            const auto values = item.at("data").get<std::vector<std::uint8_t>>();
            checked(
                H5Dwrite(dataset, H5T_NATIVE_UINT8, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()));
        } else {
            const auto values = item.at("data").get<std::vector<std::int64_t>>();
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
} // namespace

int main() {
    try {
        Json request;
        std::cin >> request;
        if (request.at("operation") == "fixture_hdf5") {
            materialize(request);
            const auto hash = chipcae::io::file_sha256(request.at("path").get<std::string>());
            if (!hash)
                throw std::runtime_error("fixture file hash failed");
            std::cout << Json{{"sha256", hash->hex}, {"bytes", hash->bytes}} << '\n';
        } else {
            std::cout << receipt_under_test(request) << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "test driver failure: " << error.what() << '\n';
        return 2;
    }
}
