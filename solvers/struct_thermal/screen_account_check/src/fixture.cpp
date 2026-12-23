#include "screen_account_check/fixture.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace screen_account_check {
namespace {
void need(bool ok, const char* code) {
    if (!ok)
        throw std::runtime_error(code);
}
std::size_t index(const Json& j) {
    need(j.is_int64() || j.is_uint64(), "validation.integer");
    if (j.is_int64())
        need(j.as<std::int64_t>() >= 0, "validation.integer");
    const auto v = j.as<std::uint64_t>();
    need(v <= std::numeric_limits<std::size_t>::max() && v <= 9007199254740991ULL,
         "validation.integer");
    return static_cast<std::size_t>(v);
}
double number(const Json& j) {
    need(j.is_number() && std::isfinite(j.as<double>()), "validation.finite");
    return j.as<double>();
}
void finite(const Json& j) {
    if (j.is_number())
        (void)number(j);
    else if (j.is_array())
        for (const auto& x : j.array_range())
            finite(x);
    else if (j.is_object())
        for (const auto& x : j.object_range())
            finite(x.value());
}
std::string string(const Json& j) {
    need(j.is_string() && !j.as<std::string>().empty(), "validation.string");
    return j.as<std::string>();
}
void shape(const Json& j, std::size_t n) {
    need(j.is_array() && j.size() == n, "validation.shape");
}
} // namespace
Fixture parse_fixture(const Json& f) {
    need(f.is_object() && f.contains("schema") && f["schema"] == Json("screen-account-fixture/2"),
         "validation.schema");
    finite(f);
    need(f.contains("units") && f["units"].is_object(), "UNIT_MISMATCH");
    for (auto [key, unit] : {std::pair{"length", "m"},
                             {"power", "W"},
                             {"temperature", "K"},
                             {"conductivity", "W/(m*K)"}})
        need(f["units"].contains(key) && f["units"][key] == Json(unit), "UNIT_MISMATCH");
    need(f.contains("cells") && f["cells"].is_array() && !f["cells"].empty(), "validation.cells");
    need(f.contains("layers") && f["layers"].is_array() && !f["layers"].empty(),
         "validation.layer");
    need(f.contains("tensor") && f["tensor"].is_array() && !f["tensor"].empty(),
         "validation.material");
    Fixture a;
    a.input = f;
    constexpr std::array<const char*, 3> names{"x", "y", "z"};
    std::size_t count = 1;
    for (std::size_t d = 0; d < 3; ++d) {
        const auto& axis = f.at("axes").at(names[d]);
        need(axis.is_array() && axis.size() >= 2, "validation.axes");
        a.sizes[d] = axis.size() - 1;
        need(count <= std::numeric_limits<std::size_t>::max() / a.sizes[d], "validation.overflow");
        count *= a.sizes[d];
        for (std::size_t i = 0; i < axis.size(); ++i) {
            const double x = number(axis[i]);
            need(i == 0 || x > number(axis[i - 1]), "validation.axes");
        }
    }
    // Validate cardinality and byte products before allocating derived arrays.
    need(count == f["cells"].size(), "validation.shape");
    need(count <= std::numeric_limits<std::size_t>::max() / sizeof(Cell), "validation.overflow");
    for (std::size_t d = 0; d < 3; ++d)
        for (const auto& v : f["axes"][names[d]].array_range())
            a.axes[d].push_back(number(v));
    for (const auto& t : f["tensor"].array_range()) {
        const auto kind = index(t.at("kind"));
        need(kind <= 1, "validation.material");
        shape(t.at("diag"), 3);
        std::array<double, 3> diag{};
        for (std::size_t d = 0; d < 3; ++d) {
            diag[d] = number(t["diag"][d]);
            need(diag[d] > 0, "validation.material");
        }
        need(kind != 0 || (diag[0] == diag[1] && diag[1] == diag[2]), "validation.material");
        a.tensors.push_back(diag);
    }
    std::set<std::string> dies, layers;
    for (const auto& d : f.at("die_ids").array_range())
        need(dies.insert(string(d)).second, "identity");
    need(!dies.empty(), "identity");
    for (const auto& l : f["layers"].array_range())
        need(layers.insert(string(l)).second, "identity");
    need(f.at("blocks").is_array() && !f["blocks"].empty(), "validation.coverage");
    need(f.at("sources").is_array(), "validation.shape");
    std::vector<std::size_t> cover(count, std::numeric_limits<std::size_t>::max());
    for (const auto& b : f["blocks"].array_range()) {
        Block block{};
        block.id = index(b.at("block_id"));
        need(block.id == a.blocks.size(), "identity");
        block.tensor = index(b.at("tensor"));
        need(block.tensor < a.tensors.size(), "validation.material");
        block.die = string(b.at("die_id"));
        need(dies.contains(block.die), "validation.reference");
        need(layers.contains(string(b.at("layer"))), "validation.layer");
        need(b.at("source_id").is_int64() || b["source_id"].is_uint64(), "validation.integer");
        const auto& source = b["source_id"];
        if (!(source.is_int64() && source.as<std::int64_t>() == -1)) {
            need(!source.is_int64() || source.as<std::int64_t>() >= 0, "validation.reference");
            need(source.as<std::uint64_t>() < f["sources"].size(), "validation.reference");
            need(string(f["sources"][source.as<std::uint64_t>()].at("die_id")) == block.die,
                 "validation.reference");
        }
        (void)index(b.at("region"));
        shape(b.at("bounds"), 6);
        for (std::size_t d = 0; d < 3; ++d) {
            const auto lo = index(b["bounds"][2 * d]), hi = index(b["bounds"][2 * d + 1]);
            need(lo < hi && hi <= a.sizes[d], "validation.coverage");
            block.bounds[2 * d] = lo;
            block.bounds[2 * d + 1] = hi;
        }
        const auto& q = block.bounds;
        for (auto j = q[2]; j < q[3]; ++j)
            for (auto i = q[0]; i < q[1]; ++i)
                for (auto k = q[4]; k < q[5]; ++k) {
                    const auto c = (j * a.sizes[0] + i) * a.sizes[2] + k;
                    need(cover[c] == std::numeric_limits<std::size_t>::max(),
                         "validation.coverage");
                    cover[c] = block.id;
                }
        a.blocks.push_back(block);
    }
    need(std::none_of(cover.begin(),
                      cover.end(),
                      [](auto b) { return b == std::numeric_limits<std::size_t>::max(); }),
         "validation.coverage");
    std::set<std::size_t> ids;
    for (std::size_t c = 0; c < count; ++c) {
        const auto& v = f["cells"][c];
        Cell cell{};
        cell.id = index(v.at("cell_id"));
        need(ids.insert(cell.id).second, "identity");
        cell.block = index(v.at("block_id"));
        need(cell.block == cover[c], "validation.coverage");
        cell.die = string(v.at("die_id"));
        need(cell.die == a.blocks[cell.block].die, "validation.reference");
        shape(v.at("center"), 3);
        const std::array<std::size_t, 3> at{
            (c / a.sizes[2]) % a.sizes[0], c / (a.sizes[0] * a.sizes[2]), c % a.sizes[2]};
        double volume = 1;
        for (std::size_t d = 0; d < 3; ++d) {
            cell.center[d] = number(v["center"][d]);
            need(cell.center[d] == (a.axes[d][at[d]] + a.axes[d][at[d] + 1]) / 2,
                 "validation.geometry");
            volume *= a.axes[d][at[d] + 1] - a.axes[d][at[d]];
        }
        cell.volume = number(v.at("volume"));
        need(cell.volume > 0, "validation.volume");
        need(cell.volume == volume, "validation.geometry");
        cell.power = number(v.at("Q"));
        cell.temperature = number(v.at("T"));
        a.cells.push_back(cell);
    }
    const auto& e = f.at("equation");
    need(e.contains("reference") && e["reference"].is_number(), "validation.reference");
    a.reference = number(e["reference"]);
    need(e.at("precision") == Json("f8"), "operator.precision");
    for (auto key : {"dof_cv", "cv_dof", "x", "rhs", "gx_W_K", "gy_W_K", "gz_W_K"})
        shape(e.at(key), count);
    for (std::size_t c = 0; c < count; ++c) {
        a.dof_cv.push_back(index(e["dof_cv"][c]));
        a.cv_dof.push_back(index(e["cv_dof"][c]));
        a.x.push_back(number(e["x"][c]));
        a.rhs.push_back(number(e["rhs"][c]));
        for (std::size_t d = 0; d < 3; ++d)
            a.conductance[d].push_back(number(e[std::array{"gx_W_K", "gy_W_K", "gz_W_K"}[d]][c]));
    }
    for (std::size_t d = 0; d < count; ++d) {
        const auto c = a.dof_cv[d];
        need(c < count && a.cv_dof[c] == d, "validation.reference");
        // This method's currently frozen DOF convention is identity, not a historical gid.
        need(c == d, "validation.reference");
        need(a.cells[c].temperature == a.x[d] + a.reference, "validation.reference");
    }
    shape(e.at("order"), 6);
    std::set<std::string> directions;
    for (const auto& s : e["order"].array_range())
        directions.insert(string(s));
    need(directions == std::set<std::string>{"x-", "x+", "y-", "y+", "z-", "z+"}, "operator.order");
    return a;
}
} // namespace screen_account_check
