#pragma once
#include "chipcae/mesh/screen_patch_check/v1.hpp"

#include <bit>
#include <cmath>
#include <stdexcept>

namespace chipcae::mesh::screen_patch_check::v1 {
inline void require(bool ok, const char* why) {
    if (!ok)
        throw std::invalid_argument(why);
}
inline double finite(double x) {
    require(std::isfinite(x), "nonfinite or overflow");
    return x;
}
inline bool bits(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}
double number(const Json& value);
Index integer(const Json& value);
std::string key(const Json& value);
template <class T>
Json array(const T& values) {
    Json a = Json::array();
    for (auto x : values)
        a.push_back(x);
    return a;
}
// Object rows inherit case_id and check_id from the enclosing check.
struct Check {
    std::string name;
    Json rows = Json::array();
    std::size_t failures = 0;
    bool unknown = false;
    explicit Check(std::string id) : name(std::move(id)) {}
    void row(const std::string& id,
             Json expected,
             Json actual,
             bool ok,
             const char* reason,
             const char* unit = "1",
             Json detail = nullptr,
             bool known = true);
    void numeric(const std::string& id,
                 double expected,
                 double actual,
                 const char* unit,
                 Json detail = nullptr,
                 bool exact = true);
    void finish(ReportV1& result, const std::string& id);
};
inline Vec center(const InputV1& v, const Cell& c) {
    Vec p{};
    for (int d = 0; d < 3; ++d)
        p[d] = finite((double(c.region.box[d]) + c.region.box[d + 3]) * 0.5 * v.scale);
    return p;
}
double field(const InputV1& v, const Vec& p);
void coverage(const InputV1& v, Check& check);
void faces(const InputV1& v, Check& area, Check& balance, Check& linear, bool exact);
void temperatures(const InputV1& v, Check& linear, ReportV1& result, bool exact);
Json evidence(const Json& value, const std::string& id, ReportV1& result);
} // namespace chipcae::mesh::screen_patch_check::v1
