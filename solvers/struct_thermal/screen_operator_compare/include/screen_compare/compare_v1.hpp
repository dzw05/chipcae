#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chipcae::screen_compare::v1 {
using Field = std::vector<double>;
using Triple = std::array<double, 3>;
constexpr double absent = std::numeric_limits<double>::quiet_NaN();
constexpr std::array modes{"sparse", "stencil", "matrix_free"};
constexpr std::array scenarios{"cold", "multi_rhs", "reassemble"};

struct Source {
    Triple lo_m, hi_m;
    double watts;
};
struct ComparisonInputV1 {
    std::array<Field, 3> axes_m;
    // All cell arrays here are in contract order, including returned observations.
    std::vector<Triple> k_W_mK;
    std::vector<Source> sources;
    double bottom_K, ambient_K, reference_K, h_W_m2K;
};
struct RunPlanV1 {
    ComparisonInputV1 grid;
    std::vector<Field> probes;
    Field power_scales;
    std::string scenario;
    std::string method = "cc_struct_tpfa/1";
};

struct GateInput {
    double original_relative = 0, cell_W = 0, global_W = 0;
    std::array<std::optional<double>, 4> sides_W{0, 0, 0, 0};
    bool native_converged = true;
};
struct Decision {
    std::string residual, cell, global, native, overall;
    std::array<std::string, 4> sides;
    bool operator==(const Decision&) const = default;
};
struct Evidence {
    std::string status, source, reason, owner;
    std::string code_rule, contract_rule;
};
struct Delta {
    double max_abs = absent;
    std::optional<double> relative_l2;
    bool zero_denominator = false;
    std::string unit;
};
struct OperatorCheck {
    Delta difference;
    double criterion = absent;
    Evidence applicability;
    bool diagnostic_only = false;
    std::string status = "";
};
struct Comparisons {
    std::vector<Delta> ax, residual, temperature, flux;
};
struct Solve {
    Field source_W, rhs_W, rise_K, temperature_K, ordinary_W, compensated_W;
    // Six independently recovered outward powers per CV in xmin..zmax side order.
    Field flux_W;
    std::optional<double> native_relative;
    bool zero_rhs = false;
    int iterations = -1;
    bool native_converged = false;
    Decision gates;
    bool native_audit = false;
    double ordinary_relative = absent, replay_relative = absent;
    GateInput audit;
    Delta replay_flux, replay_residual, replay_source;
    double power_scale = absent;
    double injected_W = 0, external_W = 0, max_jump_W = 0;
    std::string failure;
};
struct Measurements {
    std::string hardware, compiler, backend, precision, pc, transfer, solver_revision;
    int threads = 0, max_iterations = 0;
    double tolerance = absent;
    std::size_t process = 0, preparations = 0, pc_builds = 0, applies = 0, solves = 0;
    double setup_s = absent, pc_s = absent, apply_s = absent, solve_s = absent;
    double audit_s = absent, wall_s = absent;
    double sparse_build_s = 0;
    std::size_t sparse_builds = 0, operator_bytes = 0;
    std::string hierarchy;
    std::size_t peak_rss_bytes = 0;
    std::optional<std::size_t> exchange_bytes;
};
struct Conductances {
    // Contract order, plus-face boundary slots zero. One bottom/top per column.
    std::array<Field, 3> positive;
    Field bottom, top;
};
struct Row {
    std::string mode, method, scenario;
    std::size_t cells = 0;
    ComparisonInputV1 actual;
    Measurements measured;
    Conductances conductance;
    Delta replay_conductance;
    std::vector<Delta> replay_ax;
    std::vector<Field> applied_to, ax_W;
    std::vector<Solve> solutions;
    Comparisons versus_sparse;
    Field rho; // || |A||x| ||_2 / ||Ax||_2, one per probe
};
struct ComparisonReportV1 {
    std::string status;
    double elapsed_s = 0;
    std::size_t peak_rss_bytes = 0;
    std::string failure;
    std::vector<Row> matched, optimized;
    std::map<std::string, Evidence> evidence;
};
struct Dispatch {
    std::string status, executable_version, screen_sources;
    std::optional<bool> eligible;
    std::size_t launches = 0;
};
struct IndexMap {
    std::string status;
    std::vector<std::size_t> forward, inverse;
};

ComparisonReportV1 compare(const RunPlanV1&, const std::filesystem::path& scratch = ".");
OperatorCheck compare_ax(const Field& baseline, const Field& candidate);
std::string review(const RunPlanV1&, const ComparisonReportV1&);
Decision assess(const GateInput&);
Dispatch dispatch(std::string_view solver_lock, std::string_view verification_lock);
IndexMap indices(std::size_t nx, std::size_t ny, std::size_t nz);
std::string validate_case(std::string_view json);
std::string write_f8(const std::filesystem::path&, const Field&);
Field read_f8(const std::filesystem::path&);
} // namespace chipcae::screen_compare::v1
