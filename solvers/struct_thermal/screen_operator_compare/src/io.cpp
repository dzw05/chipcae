#include "backend_v1.hpp"
#include "core_build.hpp"
#include "driver.hpp"
#include "sha256_stream.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <jsoncons/json.hpp>
#include <stdexcept>

namespace chipcae::screen_compare::v1 {
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559 &&
              std::endian::native == std::endian::little);
std::string write_f8(const std::filesystem::path& path, const Field& values) {
    if (!std::ranges::all_of(values, [](double x) { return std::isfinite(x); }))
        return "INPUT_INVALID";
    auto f = std::fopen(path.c_str(), "wbx");
    if (!f)
        return "IO_ERROR";
    auto n = std::fwrite(values.data(), sizeof(double), values.size(), f);
    return std::fclose(f) == 0 && n == values.size() ? "OK" : "IO_ERROR";
}
Field read_f8(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    auto bytes = file.tellg();
    if (bytes < 0 || bytes % 8)
        return {};
    Field values(std::size_t(bytes) / 8);
    if (!file.seekg(0).read(reinterpret_cast<char*>(values.data()), bytes) ||
        !std::ranges::all_of(values, [](double x) { return std::isfinite(x); }))
        return {};
    return values;
}

std::string sha256(std::string_view raw) {
    chipcae::jobmgr::detail::Sha256 hash;
    hash.update(raw);
    return hash.hex_final();
}

namespace {
using Json = jsoncons::json;
Json number(double value) {
    return std::isfinite(value) ? Json(value) : Json::null();
}
Json delta(const Delta& d) {
    Json j;
    j["max_abs"] = number(d.max_abs);
    j["relative_l2"] = number(d.relative_l2.value_or(absent));
    j["zero_denominator"] = d.zero_denominator;
    j["unit"] = d.unit;
    return j;
}
Json deltas(const std::vector<Delta>& v, bool ax = false) {
    Json j(jsoncons::json_array_arg);
    for (const auto& d : v) {
        auto item = delta(d);
        if (ax)
            item["status"] = ax_status(d);
        j.push_back(std::move(item));
    }
    return j;
}
Json measurements(const Measurements& m) {
    Json j;
    j["hardware"] = m.hardware;
    j["compiler"] = m.compiler;
    j["backend"] = m.backend;
    j["precision"] = m.precision;
    j["threads"] = m.threads;
    j["pc"] = m.pc;
    j["hierarchy"] = m.hierarchy;
    j["transfer"] = m.transfer;
    j["solver_revision"] = m.solver_revision;
    j["max_iterations"] = m.max_iterations;
    j["true_tolerance"] = m.tolerance;
    j["squared_recurrence_trigger"] = 1e-24;
    j["process"] = m.process;
    j["preparations"] = m.preparations;
    j["pc_builds"] = m.pc_builds;
    j["sparse_builds"] = m.sparse_builds;
    j["applies"] = m.applies;
    j["solves"] = m.solves;
    j["setup_s"] = m.setup_s;
    j["pc_s"] = m.pc_s;
    j["sparse_build_s"] = m.sparse_build_s;
    j["apply_s"] = m.apply_s;
    j["solve_inclusive_s"] = m.solve_s;
    j["audit_s"] = m.audit_s;
    j["wall_s"] = m.wall_s;
    j["peak_rss_bytes"] = m.peak_rss_bytes;
    j["operator_bytes"] = m.operator_bytes;
    j["exchange_bytes"] = m.exchange_bytes ? Json(*m.exchange_bytes) : Json::null();
    return j;
}

Json solution(const Solve& s) {
    Json j;
    j["power_scale"] = s.power_scale;
    j["native_converged"] = s.native_converged;
    j["native_audit"] = s.native_audit;
    j["iterations"] = s.iterations;
    j["zero_rhs"] = s.zero_rhs;
    j["native_relative"] = number(s.native_relative.value_or(absent));
    j["failure"] = s.failure;
    if (s.gates.overall.empty()) {
        j["overall"] = "FAIL";
        return j;
    }
    j["ordinary_relative"] = number(s.ordinary_relative);
    j["compensated_relative"] = s.zero_rhs ? Json::null() : number(s.audit.original_relative);
    j["replay_relative"] = number(s.replay_relative);
    j["independent_gate"] =
        s.zero_rhs ? s.gates.residual : (strict_residual(s.replay_relative) ? "PASS" : "FAIL");
    j["replay_source"] = delta(s.replay_source);
    j["replay_flux"] = delta(s.replay_flux);
    j["replay_residual"] = delta(s.replay_residual);
    j["worst_cell_signed_W"] = s.audit.cell_W;
    j["global_signed_W"] = s.audit.global_W;
    j["injected_W"] = s.injected_W;
    j["external_W"] = s.external_W;
    j["max_jump_W"] = s.max_jump_W;
    j["native"] = s.gates.native;
    j["cell"] = s.gates.cell;
    j["global"] = s.gates.global;
    j["residual"] = s.gates.residual;
    j["overall"] = s.gates.overall;
    std::size_t i = 0;
    for (std::string side : {"xmin", "xmax", "ymin", "ymax"}) {
        j[side + "_W"] = number(s.audit.sides_W[i].value_or(absent));
        j[side] = s.gates.sides[i++];
    }
    return j;
}
} // namespace

void save(const std::filesystem::path& directory,
          std::string_view raw,
          const RunPlanV1& plan,
          const ComparisonReportV1& report) {
    Json j, hashes;
    j["schema"] = "synthetic-operator-comparison/1";
    j["status"] = report.status;
    j["failure"] = report.failure;
    j["eligible"] = false;
    j["screen_sources"] = "UNVERIFIED";
    j["method"] = plan.method;
    j["scenario"] = plan.scenario;
    j["cells"] = plan.grid.k_W_mK.size();
    j["input_sha256"] = sha256(raw);
    j["contract"] = "I25@n0-thermal-method/3.2";
    j["freeze_sha256"] = "4044416c1aa486991eb8d0330704a086e2d68555b0f1d833552274464130d1f6";
    j["checker_anchor"] = "32c09f2b7d41744d7aa95f3cb7c1c9607604b196";
    j["unsigned_struct_list_sha256"] =
        "b3018a272d53166f90fbb9db0cbfbfb49ccef54219e8d8454852cc1cf5f5b74f";
    j["operator_diagnostic_only"] = false;
    j["operator_criterion"] = 1e-12;
    j["core_build"] = core_build;
    j["probe_seed"] = probe_seed;
    j["probe_distribution"] = "mt19937_64 top 53 bits U[-1,1)";
    j["independent_criterion"] = 1e-12;
    j["wall_s"] = report.elapsed_s;
    j["parent_peak_rss_bytes"] = report.peak_rss_bytes;
    j["reference_K"] = plan.grid.reference_K;
    j["bottom_K"] = plan.grid.bottom_K;
    j["ambient_K"] = plan.grid.ambient_K;
    j["h_W_m2K"] = plan.grid.h_W_m2K;
    j["order"] = "(j*nx+i)*nz+k";
    j["flux_order"] = "xmin xmax ymin ymax zmin zmax";
    j["field_format"] = "little-endian binary64";
    auto field = [&](std::string name, const Field& data) {
        if (data.empty())
            return;
        name += ".f8";
        if (write_f8(directory / name, data) != "OK")
            throw std::runtime_error("cannot write " + name);
        hashes[name] =
            sha256({reinterpret_cast<const char*>(data.data()), data.size() * sizeof(double)});
    };
    Field k;
    for (auto& tensor : plan.grid.k_W_mK)
        k.insert(k.end(), tensor.begin(), tensor.end());
    field("k_W_mK", k);
    for (int d = 0; d < 3; ++d)
        field(std::string(1, "xyz"[d]) + "_m", plan.grid.axes_m[d]);
    for (std::size_t i = 0; i < plan.probes.size(); ++i)
        field("probe." + std::to_string(i) + "_K", plan.probes[i]);
    Json evidence;
    for (auto& [key, item] : report.evidence) {
        Json value;
        value["status"] = item.status;
        value["source"] = item.source;
        value["owner"] = item.owner;
        value["reason"] = item.reason;
        value["code_rule"] = item.code_rule;
        value["contract_rule"] = item.contract_rule;
        evidence[key] = std::move(value);
    }
    j["evidence"] = std::move(evidence);
    Json matched(jsoncons::json_array_arg);
    for (auto& row : report.matched) {
        Json entry;
        entry["mode"] = row.mode;
        Json bounds(jsoncons::json_array_arg);
        if (!row.replay_ax.empty())
            for (double rho : probe_rho(row)) {
                Json bound;
                bound["rho"] = number(rho);
                bound["status"] = attainable(rho) ? "PASS" : "FAIL";
                bounds.push_back(std::move(bound));
            }
        entry["higham"] = std::move(bounds);
        entry["measurements"] = measurements(row.measured);
        entry["geometry_conductance"] = delta(row.replay_conductance);
        entry["geometry_ax"] = deltas(row.replay_ax);
        auto& diff = row.versus_sparse;
        Json vs;
        vs["ax"] = deltas(diff.ax, true);
        vs["residual"] = deltas(diff.residual);
        vs["temperature"] = deltas(diff.temperature);
        vs["flux"] = deltas(diff.flux);
        entry["versus_sparse"] = std::move(vs);
        for (int d = 0; d < 3; ++d)
            field(row.mode + ".g" + "xyz"[d] + "_W_K", row.conductance.positive[d]);
        field(row.mode + ".bottom_W_K", row.conductance.bottom);
        field(row.mode + ".top_W_K", row.conductance.top);
        for (std::size_t i = 0; i < row.ax_W.size(); ++i)
            field(row.mode + "." + std::to_string(i) + ".ax_W", row.ax_W[i]);
        Json solves(jsoncons::json_array_arg);
        for (std::size_t i = 0; i < row.solutions.size(); ++i) {
            const auto& s = row.solutions[i];
            auto prefix = row.mode + "." + std::to_string(i) + ".";
            field(prefix + "source_W", s.source_W);
            field(prefix + "rhs_W", s.rhs_W);
            field(prefix + "rise_K", s.rise_K);
            field(prefix + "temperature_K", s.temperature_K);
            field(prefix + "ordinary_W", s.ordinary_W);
            field(prefix + "compensated_W", s.compensated_W);
            field(prefix + "flux_W", s.flux_W);
            solves.push_back(solution(s));
        }
        entry["solutions"] = std::move(solves);
        matched.push_back(std::move(entry));
    }
    Json pairs(jsoncons::json_array_arg);
    for (std::size_t a = 0; a < report.matched.size(); ++a)
        for (std::size_t b = a + 1; b < report.matched.size(); ++b) {
            const auto& first = report.matched[a];
            const auto& second = report.matched[b];
            Json pair;
            pair["baseline"] = first.mode;
            pair["candidate"] = second.mode;
            std::vector<Delta> comparisons;
            for (std::size_t i = 0; i < first.ax_W.size() && i < second.ax_W.size(); ++i)
                comparisons.push_back(compare_ax(first.ax_W[i], second.ax_W[i]).difference);
            pair["ax"] = deltas(comparisons, true);
            pairs.push_back(std::move(pair));
        }
    j["operator_pairs"] = std::move(pairs);
    j["matched"] = std::move(matched);
    j["optimized"] = Json(jsoncons::json_array_arg);
    j["sha256"] = std::move(hashes);
    std::string manifest;
    j.dump(manifest, jsoncons::json_options().precision(std::numeric_limits<double>::max_digits10));
    auto write = [&](const char* name, std::string_view bytes) {
        auto f = std::fopen((directory / name).c_str(), "wbx");
        if (!f)
            throw std::runtime_error("cannot create output file");
        auto n = std::fwrite(bytes.data(), 1, bytes.size(), f);
        if (std::fclose(f) != 0 || n != bytes.size())
            throw std::runtime_error("short output");
    };
    write("input.json", raw);
    write("report.json", manifest);
}
} // namespace chipcae::screen_compare::v1
