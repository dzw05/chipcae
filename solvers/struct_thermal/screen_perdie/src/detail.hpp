#pragma once

#include <algorithm>
#include <chipcae/solvers/struct_thermal/screen_perdie/perdie_v1.hpp>
#include <cmath>
#include <numeric>
#include <utility>

namespace chipcae::solvers::struct_thermal::screen_perdie::v1::detail {
using Field = FieldViewV1;
using Region = RegionBindingV1;
inline constexpr Id max_json_integer = 9007199254740991ULL;

[[noreturn]] inline void invalid(std::string field, std::string reason) {
    throw Error{"INPUT_INVALID", std::move(field), std::move(reason)};
}
template <class F>
Failure guarded(F operation) {
    try {
        operation();
        return {};
    } catch (const Error& error) {
        return error;
    } catch (const std::ios_base::failure& e) {
        return Error{"PERSISTENCE_FAILED", "/output", e.what()};
    } catch (const std::filesystem::filesystem_error& e) {
        return Error{"PERSISTENCE_FAILED", "/scratch", e.what()};
    } catch (const std::exception& e) {
        return Error{"EXECUTION_FAILED", "/field", e.what()};
    }
}

inline bool finite(const XYZ& p) {
    return std::ranges::all_of(p, [](double x) { return std::isfinite(x); });
}
inline XYZ scale(XYZ p, double factor) {
    for (auto& x : p)
        x *= factor;
    return p;
}
inline bool contains(const Part& p, const XYZ& xyz) {
    for (Id d = 0; d < 3; ++d)
        if (xyz[d] < p.lo_m[d] || xyz[d] > p.hi_m[d])
            return false;
    return true;
}
inline XYZ center(const Part& p) {
    XYZ result;
    for (Id d = 0; d < 3; ++d)
        result[d] = std::midpoint(p.lo_m[d], p.hi_m[d]);
    return result;
}
inline std::span<const Id> support(const Field& f, Id cv) {
    return f.part.subspan(f.part_off[cv], f.part_off[cv + 1] - f.part_off[cv]);
}
struct Candidate {
    Id cv;
    XYZ xyz_m;
};
struct Peak {
    std::optional<Candidate> best;
    bool tied = false;
    void consider(const Field&, Candidate);
};
struct Die {
    const Region* region;
    const Source* source;
    double volume = 0, mean_K = 0, watts = 0, outside_volume = 0;
    Peak peak{}, outside{};
    bool fallback = false;
};
using Dies = std::vector<Die>;
struct Reading {
    XYZ xyz_um{};
    std::string_view side;
    std::vector<Id> parts;
    Id cv = 0;
    double temperature_C = 0, rise = 0;
    Failure missing;
};
// Merge requests with the corresponding saved or mapping records by full key.
// The first requests.size() indices refer to requests, the others to the lookup table.
struct ProbePlan {
    std::span<const Request> requests;
    std::span<const CorrespondenceV1> mappings;
    std::span<const Saved> saved;
    const Field* field;
    const Dies* dies;
    void check() const;
    Id size() const { return requests.size() + mappings.size() + saved.size(); }
    const Key& key(Id i) const;
    bool less(Id a, Id b) const;
    Reading read(const Key&, std::optional<Id> match, Id row) const;
};

bool identifier(std::string_view);
void check_geometry(const Field&, bool prototype);
Dies prepare(const Field&);
void convert_rise(std::span<const double>, double reference, std::span<double> absolute);
Candidate candidate(const Field&, Id, bool* fallback = nullptr);
bool precedes(const Field&, const Candidate&, const Candidate&);
void outside_spot(const Field&, Die&);
std::vector<Id> locate(const Field&, const Region&, const XYZ& xyz_m);
void write_report(std::ostream&, const ProbePlan&, const OutputOptions&, bool include_dies);
} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1::detail
