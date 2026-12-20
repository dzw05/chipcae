#include "chipcae/solvers/struct_thermal/screen_audit/v1.hpp"

#include <charconv>
#include <cmath>
#include <jsoncons/json.hpp>
#include <limits>
#include <memory>
#include <openssl/evp.h>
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
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
