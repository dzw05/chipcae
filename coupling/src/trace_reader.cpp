#include "chipcae/coupling/trace_reader.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <jsoncons/json.hpp>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
namespace chipcae::coupling {
namespace {
using Json = jsoncons::ojson;
[[noreturn]] void fail(const std::string& field, const std::string& reason) {
    throw std::runtime_error("trace evidence/" + field + ": " + reason);
}
std::size_t count(const Json& value, const std::string& field) {
    if (!value.is_uint64() || value.as<std::uint64_t>() > std::numeric_limits<std::size_t>::max())
        fail(field, "nonnegative integer required");
    return value.as<std::size_t>();
}
template <class T>
std::vector<T> read(const std::filesystem::path& root,
                    const Json& refs,
                    const std::string& name,
                    const char* dtype,
                    std::vector<std::size_t> shape) {
    const auto& ref = refs.at(name);
    if (ref.at("dtype").as<std::string>() != dtype)
        fail(name, "dtype mismatch");
    if (ref.at("order").as<std::string>() != "C")
        fail(name, "C order required");
    const auto& dims = ref.at("shape");
    if (!dims.is_array() || dims.size() != shape.size())
        fail(name, "shape rank mismatch");
    std::size_t size = sizeof(T);
    for (std::size_t d = 0; d < shape.size(); ++d) {
        if (count(dims.at(d), name) != shape[d])
            fail(name, "shape mismatch with grid/metadata");
        if (!shape[d] || shape[d] > std::numeric_limits<std::size_t>::max() / size)
            fail(name, "empty or overflowing shape");
        size *= shape[d];
    }
    if (count(ref.at("length"), name) != size)
        fail(name, "declared byte length mismatch");
    auto path = std::filesystem::path(ref.at("path").as<std::string>());
    if (path != std::filesystem::path("arrays") / (name + ".bin"))
        fail(name, "unexpected path");
    path = root / path;
    std::error_code ec;
    const bool regular = std::filesystem::is_regular_file(path, ec);
    if (ec || !regular)
        fail(name, "file size mismatch");
    const auto bytes = std::filesystem::file_size(path, ec);
    if (ec || bytes != size)
        fail(name, "file size mismatch");
    if (size > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
        fail(name, "file too large");
    std::vector<T> values(size / sizeof(T));
    std::ifstream in(path, std::ios::binary);
    in.read(reinterpret_cast<char*>(values.data()), static_cast<std::streamsize>(size));
    if (in.gcount() != static_cast<std::streamsize>(size))
        fail(name, "short read or trailing bytes");
    char trailing;
    in.get(trailing);
    if (!in.eof() || in.bad())
        fail(name, "short read or trailing bytes");
    if constexpr (std::endian::native != std::endian::little) {
        for (auto& value : values) {
            auto* bytes = reinterpret_cast<char*>(&value);
            std::reverse(bytes, bytes + sizeof(T));
        }
    }
    return values;
}
template <class T>
void native(std::vector<T>& values, std::array<std::size_t, 3> n) {
    auto exported = values;
    for (std::size_t i = 0; i < n[0]; ++i)
        for (std::size_t j = 0; j < n[1]; ++j)
            for (std::size_t k = 0; k < n[2]; ++k)
                values[(i * n[1] + j) * n[2] + k] = exported[(j * n[0] + i) * n[2] + k];
}
} // namespace
TraceArrays read_trace_evidence(const std::filesystem::path& evidence,
                                std::array<std::size_t, 3> n) try {
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
    std::ifstream in(evidence);
    if (!in)
        fail("metadata", "cannot open evidence.json");
    const auto j = Json::parse(in);
    if (j.at("schema").as<std::string>() != "chipcae.screen-trace-evidence/1")
        fail("schema", "unsupported version");
    for (auto d : n)
        if (!d || d == std::numeric_limits<std::size_t>::max())
            fail("grid", "invalid dimension");
    const auto& refs = j.at("arrays");
    const auto root = evidence.parent_path();
    TraceArrays out;
    auto axis = [&](const char* name, std::size_t dim) {
        auto v = read<double>(root, refs, name, "<f8", {dim + 1});
        for (std::size_t i = 0; i < v.size(); ++i)
            if (!std::isfinite(v[i]) || (i && v[i] <= v[i - 1]))
                fail(name, "invalid axis");
        return v;
    };
    out.x = axis("x_m", n[0]);
    out.y = axis("y_m", n[1]);
    out.z = axis("z_m", n[2]);
    const auto& ks = refs.at("k_W_mK").at("shape");
    if (!ks.is_array() || ks.size() != 2)
        fail("k_W_mK", "shape rank mismatch");
    const auto materials = count(ks.at(0), "k_W_mK");
    if (!materials)
        fail("k_W_mK", "empty tensor table");
    out.conductivity = read<double>(root, refs, "k_W_mK", "<f8", {materials, 3});
    out.layer_volume = read<double>(root, refs, "layer_volume_m3", "<f8", {j.at("layers").size()});
    const std::vector<std::size_t> shape{n[1], n[0], n[2]};
    out.material = read<std::uint32_t>(root, refs, "material", "<u4", shape);
    out.fraction = read<double>(root, refs, "fraction", "<f8", shape);
    out.vertical_fraction = read<double>(root, refs, "vertical_fraction", "<f8", shape);
    out.through = read<std::uint8_t>(root, refs, "through", "|u1", shape);
    out.direction = read<std::uint8_t>(root, refs, "direction", "|u1", shape);
    out.unconfirmed = read<std::uint8_t>(root, refs, "unconfirmed", "|u1", shape);
    for (auto id : out.material)
        if (id >= materials)
            fail("material", "ID outside tensor table");
    native(out.material, n);
    native(out.fraction, n);
    native(out.vertical_fraction, n);
    native(out.through, n);
    native(out.direction, n);
    native(out.unconfirmed, n);
    return out;
} catch (const std::exception& error) {
    throw std::runtime_error(std::string("trace evidence: ") + error.what());
}
} // namespace chipcae::coupling
