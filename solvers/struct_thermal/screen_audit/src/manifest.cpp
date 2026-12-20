#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <charconv>
#include <cmath>
#include <jsoncons/json.hpp>
#include <limits>
#include <memory>
#include <openssl/evp.h>
#include <set>
#include <stdexcept>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
namespace {
std::string number(double value) {
    if (!std::isfinite(value))
        throw std::invalid_argument("nonfinite canonical number");
    if (value == 0)
        return "0";
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (result.ec != std::errc{})
        throw std::invalid_argument("number conversion");
    std::string text(buffer, result.ptr);
    auto exp = text.find_first_of("eE");
    if (exp == std::string::npos)
        return text;
    int exponent = std::stoi(text.substr(exp + 1));
    auto mantissa = text.substr(0, exp);
    bool negative = mantissa.front() == '-';
    if (negative)
        mantissa.erase(0, 1);
    auto dot = mantissa.find('.');
    int decimal =
        dot == std::string::npos ? static_cast<int>(mantissa.size()) : static_cast<int>(dot);
    if (dot != std::string::npos)
        mantissa.erase(dot, 1);
    decimal += exponent;
    std::string out;
    if (exponent >= -6 && exponent < 21) {
        if (decimal <= 0)
            out = "0." + std::string(static_cast<std::size_t>(-decimal), '0') + mantissa;
        else if (static_cast<std::size_t>(decimal) >= mantissa.size())
            out = mantissa + std::string(static_cast<std::size_t>(decimal) - mantissa.size(), '0');
        else {
            out = mantissa;
            out.insert(static_cast<std::size_t>(decimal), ".");
        }
    } else {
        out = mantissa.substr(0, 1);
        if (mantissa.size() > 1)
            out += "." + mantissa.substr(1);
        int e = decimal - 1;
        out += "e";
        if (e >= 0)
            out += "+";
        out += std::to_string(e);
    }
    return negative ? "-" + out : out;
}
std::string canonical(const jsoncons::json& value) {
    if (value.is_object()) {
        std::string out = "{";
        bool first = true;
        for (const auto& kv : value.object_range()) {
            if (!first)
                out += ",";
            first = false;
            out += jsoncons::json(kv.key()).to_string() + ":" + canonical(kv.value());
        }
        return out + "}";
    }
    if (value.is_array()) {
        std::string out = "[";
        bool first = true;
        for (const auto& v : value.array_range()) {
            if (!first)
                out += ",";
            first = false;
            out += canonical(v);
        }
        return out + "]";
    }
    if (value.is_number()) {
        double v = value.as<double>();
        if ((value.is_int64() || value.is_uint64()) && std::abs(v) > 9007199254740991.)
            throw std::invalid_argument("unsafe integer");
        return number(v);
    }
    return value.to_string();
}
} // namespace
Error canonical_digest(const std::string& type, const std::string& metadata, std::string& digest) {
    try {
        auto payload = jsoncons::json::parse(metadata);
        jsoncons::json preimage = jsoncons::json::array();
        preimage.push_back(type);
        preimage.push_back("screen-c14n/1");
        preimage.push_back(payload);
        auto bytes = canonical(preimage);
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),
                                                                    EVP_MD_CTX_free);
        unsigned char result[EVP_MAX_MD_SIZE];
        unsigned int length = 0;
        if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1 ||
            EVP_DigestUpdate(ctx.get(), bytes.data(), bytes.size()) != 1 ||
            EVP_DigestFinal_ex(ctx.get(), result, &length) != 1)
            return {"manifest", "SHA256 failure"};
        constexpr char hex[] = "0123456789abcdef";
        digest.clear();
        for (unsigned int i = 0; i < length; ++i) {
            digest += hex[result[i] >> 4];
            digest += hex[result[i] & 15];
        }
        return {};
    } catch (const std::exception& e) {
        return {"manifest", e.what()};
    }
}
Error validate_metadata(const StructuredProductionViewV1& v) {
    try {
        auto mg = jsoncons::json::parse(v.mg_json), order = jsoncons::json::parse(v.order_json),
             binding = jsoncons::json::parse(v.binding_json);
        if (!mg.is_object() || !order.is_object() || !binding.is_object() || !mg.contains("pc") ||
            !mg.contains("arrays"))
            return {"metadata", "missing actual metadata"};
        std::set<std::string> supplied;
        for (const auto& a : v.raw_arrays) {
            if (!supplied.insert(a.path).second)
                return {"metadata", "duplicate logical array"};
            std::size_t width = a.dtype == "u1" ? 1 : a.dtype == "ascii96" ? 96 : 8;
            if (a.dtype != "u1" && a.dtype != "f8" && a.dtype != "i8" && a.dtype != "ascii96")
                return {"metadata", "unsupported raw dtype"};
            std::size_t count = 1;
            for (auto d : a.shape) {
                if (!d || count > std::numeric_limits<std::size_t>::max() / d / width)
                    return {"metadata", "raw array overflow"};
                count *= d;
            }
            if (a.little_endian_bytes.size() != count * width)
                return {"metadata", "truncated raw array"};
        }
        const auto& arrays = mg.at("arrays");
        if (!arrays.is_array())
            return {"metadata", "mg arrays not a list"};
        std::set<std::string> referenced;
        for (const auto& item : arrays.array_range()) {
            auto path =
                item.is_string() ? item.as<std::string>() : item.at("path").as<std::string>();
            if (!referenced.insert(path).second || !supplied.contains(path) ||
                path.find("/struct/mg_arrays/") != 0)
                return {"metadata", "missing or duplicate mg original"};
        }
        if (mg.at("pc").as<std::string>() != "none" &&
            (arrays.empty() || !mg.contains("application_order") || !mg.contains("levels")))
            return {"metadata", "missing actual coarse arrays or application order"};
        return {};
    } catch (const std::exception& e) {
        return {"metadata", e.what()};
    }
}
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
