#include <algorithm>
#include <chipcae/io/screen_receipt/codec.hpp>
#include <cmath>
#include <set>
namespace chipcae::io::screen_receipt {
Json project_hmm_load(const Json& audit) {
    const auto off = audit.at("row_off").get<std::vector<std::size_t>>();
    const auto col = audit.at("col").get<std::vector<std::size_t>>();
    const auto a = audit.at("A_W_K").get<std::vector<double>>();
    const auto x = audit.at("x_K").get<std::vector<double>>();
    auto invalid = [] {
        throw CodecError({"INTEGRITY_FAILED",
                          "artifacts/audit.h5",
                          "/files/0",
                          "invalid HMM CSR or projection"});
    };
    if (off.size() != x.size() + 1 || off.front() != 0 || off.back() != col.size() ||
        col.size() != a.size() || audit.at("rhs_W").size() != x.size() ||
        !std::is_sorted(off.begin(), off.end()))
        invalid();
    for (std::size_t row = 0; row < x.size(); ++row) {
        std::set<std::size_t> seen;
        for (auto i = off[row]; i < off[row + 1]; ++i)
            if (col[i] >= x.size() || !seen.insert(col[i]).second || !std::isfinite(a[i]))
                invalid();
    }
    const auto v = audit.at("source_vector").get<std::vector<double>>();
    if (v.size() != 4)
        invalid();
    Json loads = Json::array();
    for (const auto& row : audit.at("local_L")) {
        if (row.size() != 4)
            invalid();
        // Error-free compensated dot sum for the four original source components.
        double total = 0, correction = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const double term = row.at(i).get<double>() * v[i];
            if (!std::isfinite(term))
                invalid();
            const double next = total + term;
            correction +=
                std::abs(total) >= std::abs(term) ? (total - next) + term : (term - next) + total;
            total = next;
        }
        loads.push_back(total + correction);
    }
    // Preserve independently measured sides; this projection alone does not validate recovery.
    return Json{{"audit", audit},
                {"projected_load_W", loads},
                {"out_lo_W", audit.at("out_lo_W")},
                {"out_hi_W", audit.at("out_hi_W")},
                {"recovery_status", "UNVERIFIED"},
                {"eligible", false}};
}
} // namespace chipcae::io::screen_receipt
