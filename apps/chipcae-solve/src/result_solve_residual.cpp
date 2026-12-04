#include "result_solve_residual.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <jsoncons/json.hpp>
#include <limits>
#include <random>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace chipcae::solve {
namespace {
using json = jsoncons::json;
namespace fs = std::filesystem;

bool valid_field(std::string_view field) {
    return field == "thermal" || field == "mechanics";
}

void check(PetscErrorCode code, std::string_view operation) {
    if (code != PETSC_SUCCESS)
        throw std::runtime_error(std::string(operation) + ": PETSc error " + std::to_string(code));
}

// Cleanup completes before the caller returns its status, including on an exception.
struct Vector {
    Vec value = nullptr;
    ResidualStatus& status;
    explicit Vector(ResidualStatus& result) : status(result) {}
    Vector(const Vector&) = delete;
    Vector& operator=(const Vector&) = delete;
    ~Vector() {
        if (value) {
            const auto code = VecDestroy(&value);
            if (code != PETSC_SUCCESS && status.error.empty())
                status.error = "VecDestroy: PETSc error " + std::to_string(code);
        }
    }
};

struct ArrayRead {
    Vec vector;
    const PetscScalar* values = nullptr;
    ResidualStatus& status;
    ArrayRead(Vec vec, ResidualStatus& result) : vector(vec), status(result) {
        check(VecGetArrayRead(vector, &values), "VecGetArrayRead");
    }
    ArrayRead(const ArrayRead&) = delete;
    ArrayRead& operator=(const ArrayRead&) = delete;
    ~ArrayRead() {
        const auto code = VecRestoreArrayRead(vector, &values);
        if (code != PETSC_SUCCESS && status.error.empty())
            status.error = "VecRestoreArrayRead: PETSc error " + std::to_string(code);
    }
};

double true_residual(Mat A, Vec x, Vec b, Vec residual) {
    check(MatMult(A, x, residual), "true residual MatMult");
    check(VecAYPX(residual, -1, b), "true residual b-Ax");
    PetscReal norm = 0;
    check(VecNorm(residual, NORM_2, &norm), "true residual VecNorm");
    return static_cast<double>(norm);
}

// Match Unicode default case folding against this ASCII key. The only non-ASCII
// mapping that can contribute to "solve_residuals" is U+017F (long s -> s).
// Other multi-character folds (e.g. ss, st, fi) cannot occur in this key.
bool folds_to_residual_key(std::string_view key) {
    constexpr std::string_view expected = "solve_residuals";
    std::size_t offset = 0;
    for (const char wanted : expected) {
        if (offset == key.size())
            return false;
        auto value = static_cast<unsigned char>(key[offset++]);
        if (value >= 'A' && value <= 'Z')
            value = static_cast<unsigned char>(value + ('a' - 'A'));
        else if (value == 0xC5 && offset < key.size() &&
                 static_cast<unsigned char>(key[offset]) == 0xBF) {
            ++offset;
            value = 's';
        }
        if (value != static_cast<unsigned char>(wanted))
            return false;
    }
    return offset == key.size();
}

json synthetic_template() {
    // Required-field values from the frozen I6 synthetic nightly sample. There
    // is deliberately no runtime dependency on the repository's test fixtures.
    return json::parse(R"({
        "schema":"chipcae.vv_result/0.2",
        "case_id":"i6-subset-synthetic",
        "data_class":"synthetic",
        "label":"计划值",
        "date":"20261120",
        "commit":"e8e86ce",
        "qoi":{"T_max":370.0,"U_mag_max":2.5e-6,"warpage_pv":1.25e-6},
        "verdict":"fail"
    })");
}

std::string validate_report(const SolveResidualReport& report) {
    if (report.linear_solves.empty() && !report.balance)
        return "empty_report";
    for (const auto& solve : report.linear_solves) {
        if (!valid_field(solve.field))
            return "invalid_field";
        if (!std::isfinite(solve.initial_true_residual) ||
            !std::isfinite(solve.final_true_residual))
            return "nonfinite_residual";
    }
    if (report.balance) {
        const auto& b = *report.balance;
        if (!std::isfinite(b.net_heat_flux) || !std::isfinite(b.source_power) ||
            !std::isfinite(b.heat_imbalance) ||
            !std::all_of(std::begin(b.net_force), std::end(b.net_force), [](double value) {
                return std::isfinite(value);
            }))
            return "nonfinite_residual";
    }
    return {};
}

json residuals_json(const SolveResidualReport& report) {
    json residuals;
    residuals["norm"] = "unpreconditioned_true_residual_l2";
    json solves = json::array();
    for (const auto& solve : report.linear_solves) {
        json entry;
        entry["field"] = solve.field;
        entry["ksp_type"] = solve.ksp_type;
        entry["pc_type"] = solve.pc_type;
        entry["iterations"] = solve.iterations;
        entry["initial_true_residual"] = solve.initial_true_residual;
        entry["final_true_residual"] = solve.final_true_residual;
        entry["converged_reason"] = solve.converged_reason;
        entry["converged"] = solve.converged;
        solves.push_back(std::move(entry));
    }
    residuals["linear_solves"] = std::move(solves);
    if (report.balance) {
        const auto& b = *report.balance;
        json balance;
        balance["net_heat_flux"] = b.net_heat_flux;
        balance["source_power"] = b.source_power;
        balance["heat_imbalance"] = b.heat_imbalance;
        json force = json::array();
        for (const double value : b.net_force)
            force.push_back(value);
        balance["net_force"] = std::move(force);
        residuals["balance"] = std::move(balance);
    }
    return residuals;
}

std::runtime_error io_error(std::string_view operation) {
    return std::runtime_error(std::string(operation) + ": " +
                              std::error_code(errno, std::generic_category()).message());
}

class TemporaryFile {
public:
    TemporaryFile(const fs::path& destination, ResidualStatus& status) : status_(status) {
        std::random_device random;
        for (int attempt = 0; attempt < 100; ++attempt) {
            path_ = destination;
            path_ += ".tmp-" + std::to_string(random()) + "-" + std::to_string(random());
            // C11 exclusive creation prevents clobbering another writer's temp file.
            file_ = std::fopen(path_.c_str(), "wbx");
            if (file_)
                return;
            if (errno != EEXIST)
                throw io_error("create temporary result");
        }
        throw std::runtime_error("create temporary result: name collisions");
    }
    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;
    ~TemporaryFile() {
        if (file_ && std::fclose(file_) != 0 && status_.error.empty())
            status_.error = "close temporary result during cleanup failed";
        if (!path_.empty()) {
            std::error_code error;
            fs::remove(path_, error);
            if (error && status_.error.empty())
                status_.error = "remove temporary result: " + error.message();
        }
    }
    void write_and_replace(std::string_view contents, const fs::path& destination) {
        if (std::fwrite(contents.data(), 1, contents.size(), file_) != contents.size())
            throw io_error("write temporary result");
        if (std::fflush(file_) != 0)
            throw io_error("flush temporary result");
        const auto code = std::fclose(file_);
        file_ = nullptr;
        if (code != 0)
            throw io_error("close temporary result");
        fs::rename(path_, destination);
        path_.clear();
    }

private:
    fs::path path_;
    std::FILE* file_ = nullptr;
    ResidualStatus& status_;
};
} // namespace

ResidualStatus record_ksp_true_residual(KSP ksp, Mat A, Vec x, Vec b, std::string_view field) {
    ResidualStatus status;
    auto& record = status.record;
    record.field = field;
    if (!valid_field(field)) {
        status.error = "invalid_field";
        return status;
    }
    if (!ksp || !A || !x || !b) {
        status.error = "null_petsc_object";
        return status;
    }
    try {
        const char* type = nullptr;
        check(KSPGetType(ksp, &type), "KSPGetType");
        if (type)
            record.ksp_type = type;
        PC pc = nullptr;
        check(KSPGetPC(ksp, &pc), "KSPGetPC");
        check(PCGetType(pc, &type), "PCGetType");
        if (type)
            record.pc_type = type;
        PetscInt iterations = 0;
        check(KSPGetIterationNumber(ksp, &iterations), "KSPGetIterationNumber");
        if (iterations < 0 || iterations > std::numeric_limits<int>::max())
            throw std::runtime_error("KSPGetIterationNumber: count outside int range");
        record.iterations = static_cast<int>(iterations);
        KSPConvergedReason reason = KSP_CONVERGED_ITERATING;
        check(KSPGetConvergedReason(ksp, &reason), "KSPGetConvergedReason");
        record.converged_reason = KSPConvergedReasons[reason];

        KSPNormType norm = KSP_NORM_NONE;
        check(KSPGetNormType(ksp, &norm), "KSPGetNormType");
        if (norm != KSP_NORM_UNPRECONDITIONED) {
            check(KSPSetNormType(ksp, KSP_NORM_UNPRECONDITIONED), "KSPSetNormType");
            check(KSPGetNormType(ksp, &norm), "verify KSPGetNormType");
            if (norm != KSP_NORM_UNPRECONDITIONED)
                throw std::runtime_error("KSP norm is not unpreconditioned");
        }

        Vector residual(status);
        check(VecDuplicate(b, &residual.value), "VecDuplicate residual");
        record.final_true_residual = true_residual(A, x, b, residual.value);
        if (!std::isfinite(record.final_true_residual)) {
            status.error = "nonfinite_residual";
        } else {
            PetscBool nonzero = PETSC_FALSE, knoll = PETSC_FALSE;
            check(KSPGetInitialGuessNonzero(ksp, &nonzero), "KSPGetInitialGuessNonzero");
            check(KSPGetInitialGuessKnoll(ksp, &knoll), "KSPGetInitialGuessKnoll");
            if (nonzero || knoll) {
                status.error = "unsupported_initial_guess: zero initial guess required";
            } else {
                // The post-solve signature cannot recover arbitrary x0. Only a zero
                // start is supported; never substitute ||b|| for a nonzero start.
                Vector zero(status);
                check(VecDuplicate(x, &zero.value), "VecDuplicate zero initial guess");
                check(VecSet(zero.value, 0), "VecSet zero initial guess");
                record.initial_true_residual = true_residual(A, zero.value, b, residual.value);
                if (!std::isfinite(record.initial_true_residual))
                    status.error = "nonfinite_residual";
                else if (reason <= 0)
                    status.error = "ksp_not_converged";
                else
                    record.converged = true;
            }
        }
    } catch (const std::exception& error) {
        status.error = error.what();
    }
    if (!status.error.empty())
        record.converged = false;
    return status;
}

ResidualStatus fill_net_force_from_residual(Mat A, Vec x, Vec b, double net_force[3]) {
    ResidualStatus status;
    if (!A || !x || !b) {
        status.error = "null_petsc_object";
        return status;
    }
    if (!net_force) {
        status.error = "null_net_force";
        return status;
    }
    std::array<double, 3> global{};
    try {
        Vector residual(status);
        check(VecDuplicate(b, &residual.value), "VecDuplicate force residual");
        check(MatMult(A, x, residual.value), "force MatMult");
        check(VecAXPY(residual.value, -1, b), "force Ax-b");
        PetscInt begin = 0, end = 0;
        check(VecGetOwnershipRange(residual.value, &begin, &end), "VecGetOwnershipRange");
        std::array<double, 3> local{};
        {
            ArrayRead array(residual.value, status);
            for (PetscInt row = begin; row < end; ++row)
                local[static_cast<std::size_t>(row % 3)] +=
                    PetscRealPart(array.values[row - begin]);
        }
        const auto code =
            MPI_Allreduce(local.data(),
                          global.data(),
                          3,
                          MPI_DOUBLE,
                          MPI_SUM,
                          PetscObjectComm(reinterpret_cast<PetscObject>(residual.value)));
        if (code != MPI_SUCCESS)
            throw std::runtime_error("net force MPI_Allreduce: error " + std::to_string(code));
        if (!std::all_of(global.begin(), global.end(), [](double v) { return std::isfinite(v); }))
            status.error = "nonfinite_residual";
    } catch (const std::exception& error) {
        status.error = error.what();
    }
    if (status.error.empty())
        std::copy(global.begin(), global.end(), net_force);
    return status;
}

ResidualStatus upsert_solve_residuals_result_json(const fs::path& result_json,
                                                  const SolveResidualReport& report) {
    ResidualStatus status;
    if (result_json.empty()) {
        status.error = "empty_path";
        return status;
    }
    try {
        json document;
        if (fs::exists(result_json)) {
            std::ifstream input(result_json, std::ios::binary);
            if (!input)
                throw std::runtime_error("cannot open existing result");
            document = json::parse(input);
            if (input.bad())
                throw std::runtime_error("cannot read existing result");
        } else {
            document = synthetic_template();
        }
        for (const auto key :
             {"schema", "case_id", "data_class", "label", "date", "commit", "qoi", "verdict"}) {
            if (!document.is_object() || !document.contains(key)) {
                status.error = "missing_required_i6_fields";
                return status;
            }
        }
        for (const auto& member : document.object_range()) {
            if (member.key() != "solve_residuals" && folds_to_residual_key(member.key())) {
                status.error = "case_variant_key";
                return status;
            }
        }
        status.error = validate_report(report);
        if (!status.error.empty())
            return status;
        document["solve_residuals"] = residuals_json(report);
        const bool pass = !report.linear_solves.empty() &&
                          std::all_of(report.linear_solves.begin(),
                                      report.linear_solves.end(),
                                      [](const auto& record) { return record.converged; });
        document["verdict"] = pass ? "pass" : "fail";
        jsoncons::json_options options;
        options.float_format(jsoncons::float_chars_format::general).precision(17);
        std::string contents;
        document.dump(contents, options);
        TemporaryFile temporary(result_json, status);
        temporary.write_and_replace(contents, result_json);
    } catch (const std::exception& error) {
        status.error = "upsert result " + result_json.string() + ": " + error.what();
    }
    return status;
}
} // namespace chipcae::solve
