#include <bit>
#include <chipcae/mesh/screen_layer_check/check.hpp>
#include <cmath>
#include <iomanip>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
namespace chipcae::mesh::screen_layer_check {
ResultV1 compare(const ObjectV1& request) try {
    using J = ObjectV1;
    const auto op = request.at("operation").as<std::string>();
    const auto& d = request.at("data");
    J a;
    if (op == "compare") {
        const auto& pts = d.at("points");
        const auto n = pts.size();
        for (const auto* key : {"baseline_K",
                                "candidate_K",
                                "material_side",
                                "read_method",
                                "baseline_cell_id",
                                "candidate_cell_id"})
            if (d.at(key).size() != n)
                throw std::runtime_error(key);
        if (!n)
            throw std::runtime_error("points");
        double peak = -std::numeric_limits<double>::infinity();
        a["delta_K"] = J::array();
        a["peak_xyz"] = J::array();
        // Samples are identified numerically by position and material side, so -0.0
        // and 0.0 are the same point. read_method is fixed to analytic/1 and is not
        // part of the identity.
        std::set<std::tuple<double, double, double, std::string>> keys;
        for (std::size_t i = 0; i < n; ++i) {
            if (!pts[i].is_array() || pts[i].size() != 3)
                throw std::runtime_error("points");
            for (const auto& coordinate : pts[i].array_range())
                if (!coordinate.is_number() || !std::isfinite(coordinate.as<double>()))
                    throw std::runtime_error("points");
            if (!d.at("material_side")[i].is_string() ||
                d.at("material_side")[i].as<std::string>().empty())
                throw std::runtime_error("material_side");
            if (!d.at("read_method")[i].is_string() ||
                d.at("read_method")[i].as<std::string>() != "analytic/1")
                throw std::runtime_error("read_method");
            auto key = std::make_tuple(pts[i][0].as<double>(),
                                       pts[i][1].as<double>(),
                                       pts[i][2].as<double>(),
                                       d.at("material_side")[i].as<std::string>());
            if (!keys.insert(key).second)
                throw std::runtime_error("duplicate sample key");
            double b = d.at("baseline_K")[i].as<double>(), c = d.at("candidate_K")[i].as<double>();
            if (!std::isfinite(b) || !std::isfinite(c))
                throw std::runtime_error("temperature");
            if (!std::isfinite(c - b))
                throw std::runtime_error("temperature delta");
            a["delta_K"].push_back(c - b);
            if (c > peak) {
                peak = c;
                a["peak_xyz"] = J::array();
            }
            if (c == peak)
                a["peak_xyz"].push_back(pts[i]);
        }
        a["peak_K"] = peak;
    } else if (op == "roundtrip") {
        a["bits"] = J::array();
        for (const auto& v : d.at("values").array_range()) {
            double x = v.as<double>();
            if (!std::isfinite(x))
                throw std::runtime_error("values");
            std::ostringstream s;
            s << std::hex << std::setfill('0') << std::setw(16) << std::bit_cast<uint64_t>(x);
            a["bits"].push_back(s.str());
        }
    } else if (op == "engineering") {
        if (!d.at("evidence").is_string())
            throw std::runtime_error("evidence");
        const auto e = d.at("evidence").as<std::string>();
        a["status"] = e == "known_violation" ? "FAIL" : "UNVERIFIED";
        a["eligible"] = false;
        a["retain_baseline"] = true;
        a["owner"] = "Zhiwei";
        a["provenance_required"] = true;
        a["conflict_both_required"] = e == "conflict";
        a["provenance"] =
            "I25@3.2 checker-lock; real adapter, same-digest method signatures and limits required";
        if (e == "conflict")
            a["conflict_sources"] =
                J::parse("[\"code evidence absent\",\"locked criterion unresolved\"]");
    } else if (op == "cost") {
        const auto& b = d.at("baseline");
        const auto& c = d.at("candidate");
        bool complete = d.contains("binding") && d.contains("candidate_binding") &&
                        d.at("binding").is_object() && d.at("binding") == d.at("candidate_binding");
        if (complete) {
            const auto& binding = d.at("binding");
            for (const auto* key :
                 {"hardware", "sha", "input", "boundary", "material", "power", "output"})
                if (!binding.contains(key) || !binding.at(key).is_string() ||
                    binding.at(key).as<std::string>().empty())
                    complete = false;
            if (!binding.contains("threads") || !binding.at("threads").is_uint64() ||
                binding.at("threads").as<uint64_t>() == 0)
                complete = false;
        }
        J delta;
        delta["stages"] = J();
        for (const auto* stage : {"import", "mapping", "assembly", "solve", "write", "exit"}) {
            if (!b.at("stages").contains(stage) || !c.at("stages").contains(stage)) {
                complete = false;
                continue;
            }
            if (!b.at("stages").at(stage).is_number())
                throw std::runtime_error("baseline.stages");
            if (!c.at("stages").at(stage).is_number())
                throw std::runtime_error("candidate.stages");
            double bv = b.at("stages").at(stage).as<double>();
            double cv = c.at("stages").at(stage).as<double>();
            if (!std::isfinite(bv) || !std::isfinite(cv) || bv < 0 || cv < 0)
                complete = false;
            delta["stages"][stage] = cv - bv;
        }
        for (const auto* key :
             {"total_wall_s", "rss_B", "pss_B", "exchange_B", "calls", "failed_wall_s"}) {
            if (!b.contains(key) || !c.contains(key)) {
                complete = false;
                continue;
            }
            if (!b.at(key).is_number())
                throw std::runtime_error(std::string("baseline.") + key);
            if (!c.at(key).is_number())
                throw std::runtime_error(std::string("candidate.") + key);
            double bv = b.at(key).as<double>(), cv = c.at(key).as<double>();
            if (!std::isfinite(bv) || !std::isfinite(cv) || bv < 0 || cv < 0)
                complete = false;
            delta[key] = cv - bv;
        }
        bool benefit = complete && delta.at("total_wall_s").as<double>() < 0;
        a["eligible"] = false;
        a["retain_baseline"] = !benefit;
        a["cost_status"] = benefit ? "PASS" : "UNVERIFIED";
        if (benefit)
            a["delta"] = delta;
    } else
        throw std::runtime_error("operation");
    return {a, false, {}};
} catch (const std::exception& e) {
    ObjectV1 actual;
    actual["error_object"] = e.what();
    return {actual, true, std::string("invalid object: ") + e.what()};
}
} // namespace chipcae::mesh::screen_layer_check
