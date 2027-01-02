#include "chipcae/solvers/struct_thermal/screen_audit/v1.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <hdf5.h>
#include <iomanip>
#include <limits>
#include <sstream>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
Error checked_shape(std::array<std::size_t, 3> n, std::size_t& count) {
    count = 1;
    for (auto v : n) {
        if (!v || count > static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max()) / v)
            return {"shape", "zero or overflow"};
        count *= v;
    }
    return {};
}
Error permute(std::array<std::size_t, 3> n,
              std::span<const double> in,
              bool forward,
              std::span<double> out) {
    std::size_t count;
    if (auto e = checked_shape(n, count))
        return e;
    if (in.size() != count || out.size() != count ||
        (std::less<const double*>{}(in.data(), out.data() + out.size()) &&
         std::less<const double*>{}(out.data(), in.data() + in.size())))
        return {"adapter", "size mismatch or alias"};
    for (std::size_t j = 0; j < n[1]; ++j)
        for (std::size_t i = 0; i < n[0]; ++i)
            for (std::size_t k = 0; k < n[2]; ++k) {
                auto p = (i * n[1] + j) * n[2] + k, c = (j * n[0] + i) * n[2] + k;
                out[forward ? c : p] = in[forward ? p : c];
            }
    return {};
}
Error enumerate(std::array<std::size_t, 3> n, const std::function<Error(const Face&)>& sink) {
    std::size_t count;
    if (auto e = checked_shape(n, count))
        return e;
    for (std::size_t a = 0; a < 3; ++a) {
        auto end = n;
        ++end[a];
        for (std::size_t j = 0; j < end[1]; ++j)
            for (std::size_t i = 0; i < end[0]; ++i)
                for (std::size_t k = 0; k < end[2]; ++k) {
                    std::array<std::size_t, 3> pos{i, j, k};
                    auto loc = pos;
                    bool low = pos[a] == 0, high = pos[a] == n[a];
                    if (!low)
                        --loc[a];
                    auto lo = (loc[1] * n[0] + loc[0]) * n[2] + loc[2];
                    std::ptrdiff_t hi = -1;
                    if (!low && !high)
                        hi = static_cast<std::ptrdiff_t>((pos[1] * n[0] + pos[0]) * n[2] + pos[2]);
                    if (auto e = sink({a,
                                       j,
                                       i,
                                       k,
                                       lo,
                                       hi,
                                       static_cast<unsigned>(low    ? 2 * a + 1
                                                             : high ? 2 * a + 2
                                                                    : 0)}))
                        return e;
                }
    }
    return {};
}
namespace {
long double series_exact(double a, double b) {
    const long double low = std::min(a, b), high = std::max(a, b);
    return low / (1 + low / high);
}
} // namespace
double series_conductance(double a, double b) {
    return static_cast<double>(series_exact(a, b));
}
Recovery recover_internal(double a, double b, double u, double v) {
    // Adapted from prototype 32c09f2b audit.cpp: common face, then independent sides.
    // Normalize conductances before weighting; no subtraction of nearly equal temperatures.
    const long double scale = std::max(a, b);
    const long double wa = a / scale, wb = b / scale;
    const long double f = (wa * u + wb * v) / (wa + wb);
    const long double lo = static_cast<long double>(a) * (static_cast<long double>(u) - f);
    const long double hi = static_cast<long double>(b) * (static_cast<long double>(v) - f);
    return {static_cast<double>(f), static_cast<double>(lo), static_cast<double>(hi), f, lo, hi};
}
Boundary recover_boundary(
    unsigned side, double g, double h, double x, double ref, double bottom, double ambient) {
    long double f = x;
    double diag = 0, rhs = 0;
    if (side == 5) {
        f = bottom - ref;
        diag = g;
        rhs = g * (bottom - ref);
    }
    if (side == 6) {
        f = (static_cast<long double>(g) * x + static_cast<long double>(h) * (ambient - ref)) /
            (static_cast<long double>(g) + h);
        diag = series_conductance(g, h);
        rhs = diag * (ambient - ref);
    }
    const long double flux =
        side == 6 ? (static_cast<long double>(x) - (ambient - ref)) * series_exact(h, g)
                  : g * (static_cast<long double>(x) - f);
    return {diag, rhs, static_cast<double>(f), static_cast<double>(flux), f, flux};
}
bool compare(Gate gate, double v) {
    if (!std::isfinite(v))
        return false;
    v = std::abs(v);
    return gate == Gate::residual ? v <= 3e-10 : v < (gate == Gate::cell ? 1e-8 : 1e-9);
}
Error replay(const ProductionAuditViewV1& v, Replay& r) {
    const auto n = v.x.size();
    if (!n || v.rhs.size() != n)
        return {"replay", "shape"};
    std::vector<long double> sum(n), correction(n);
    auto add = [&](std::size_t c, long double x) {
        auto t = sum[c] + x;
        correction[c] += std::abs(sum[c]) >= std::abs(x) ? (sum[c] - t) + x : (x - t) + sum[c];
        sum[c] = t;
    };
    auto boundary = [&] {
        for (auto b : v.boundary) {
            if (b.cv >= n || !std::isfinite(b.diag))
                return false;
            add(b.cv, static_cast<long double>(b.diag) * v.x[b.cv]);
        }
        return true;
    };
    if (v.boundary_first && !boundary())
        return {"replay", "boundary"};
    for (auto e : v.edges) {
        if (e.lo >= n || e.hi >= n || e.lo == e.hi || !(e.G > 0))
            return {"replay", "edge"};
        add(e.lo, static_cast<long double>(e.G) * (v.x[e.lo] - v.x[e.hi]));
        add(e.hi, static_cast<long double>(e.G) * (v.x[e.hi] - v.x[e.lo]));
    }
    if (!v.boundary_first && !boundary())
        return {"replay", "boundary"};
    long double bn = 0, rn = 0;
    r.zero_rhs = true;
    r.residual.resize(n);
    for (std::size_t c = 0; c < n; ++c) {
        if (!std::isfinite(v.x[c]) || !std::isfinite(v.rhs[c]))
            return {"replay", "nonfinite"};
        auto d = static_cast<long double>(v.rhs[c]) - sum[c] - correction[c];
        r.residual[c] = static_cast<double>(d);
        rn = std::hypot(rn, d);
        bn = std::hypot(bn, static_cast<long double>(v.rhs[c]));
        if (v.rhs[c] != 0)
            r.zero_rhs = false;
    }
    r.relative = static_cast<double>(r.zero_rhs ? rn : rn / bn);
    r.pass = v.native_exit == 0 && compare(Gate::residual, r.relative);
    return {};
}
Error write_f8(const std::string& path, std::span<const double> values, std::size_t chunk) {
    if (values.empty() || !chunk)
        return {"write", "empty input or chunk"};
    H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
    hid_t file = H5Fcreate(path.c_str(), H5F_ACC_EXCL, H5P_DEFAULT, H5P_DEFAULT);
    if (file < 0) {
        // A repeated identical logical request is idempotent. Conflicts and
        // damaged existing artifacts are retained and rejected.
        auto existing = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
        if (existing < 0)
            return {"write", "exclusive HDF5 create failed"};
        auto ds = H5Dopen2(existing, "/eq/x_K", H5P_DEFAULT);
        auto space = ds >= 0 ? H5Dget_space(ds) : -1;
        auto type = ds >= 0 ? H5Dget_type(ds) : -1;
        auto props = ds >= 0 ? H5Dget_create_plist(ds) : -1;
        hsize_t length = 0;
        bool same =
            space >= 0 && type >= 0 && props >= 0 && H5Sget_simple_extent_ndims(space) == 1 &&
            H5Sget_simple_extent_dims(space, &length, nullptr) >= 0 && length == values.size() &&
            H5Tequal(type, H5T_IEEE_F64LE) > 0 && H5Pget_layout(props) == H5D_CHUNKED;
        constexpr std::size_t batch = 4096;
        std::vector<double> buffer(std::min(batch, values.size()));
        for (std::size_t offset = 0; same && offset < values.size(); offset += batch) {
            hsize_t start = offset, size = std::min(batch, values.size() - offset);
            auto mem = H5Screate_simple(1, &size, nullptr);
            same =
                mem >= 0 &&
                H5Sselect_hyperslab(space, H5S_SELECT_SET, &start, nullptr, &size, nullptr) >= 0 &&
                H5Dread(ds, H5T_NATIVE_DOUBLE, mem, space, H5P_DEFAULT, buffer.data()) >= 0 &&
                std::memcmp(buffer.data(), values.data() + offset, size * sizeof(double)) == 0;
            if (mem >= 0)
                H5Sclose(mem);
        }
        if (props >= 0)
            H5Pclose(props);
        if (type >= 0)
            H5Tclose(type);
        if (space >= 0)
            H5Sclose(space);
        if (ds >= 0)
            H5Dclose(ds);
        H5Fclose(existing);
        return same ? Error{} : Error{"write", "existing artifact conflicts or is damaged"};
    }
    hid_t group = H5Gcreate2(file, "eq", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    hsize_t len = values.size(), block = std::min(chunk, values.size());
    hid_t space = H5Screate_simple(1, &len, nullptr), props = H5Pcreate(H5P_DATASET_CREATE);
    bool ok = group >= 0 && space >= 0 && props >= 0 && H5Pset_chunk(props, 1, &block) >= 0;
    hid_t ds =
        ok ? H5Dcreate2(group, "x_K", H5T_IEEE_F64LE, space, H5P_DEFAULT, props, H5P_DEFAULT) : -1;
    ok = ds >= 0;
    for (hsize_t offset = 0; ok && offset < len; offset += block) {
        hsize_t size = std::min(block, len - offset);
        hid_t mem = H5Screate_simple(1, &size, nullptr);
        ok = mem >= 0 &&
             H5Sselect_hyperslab(space, H5S_SELECT_SET, &offset, nullptr, &size, nullptr) >= 0 &&
             H5Dwrite(ds, H5T_NATIVE_DOUBLE, mem, space, H5P_DEFAULT, values.data() + offset) >= 0;
        if (mem >= 0)
            H5Sclose(mem);
    }
    if (ds >= 0)
        H5Dclose(ds);
    if (props >= 0)
        H5Pclose(props);
    if (space >= 0)
        H5Sclose(space);
    if (group >= 0)
        H5Gclose(group);
    ok = H5Fclose(file) >= 0 && ok;
    return ok ? Error{} : Error{"write", "HDF5 chunk write failed; partial file retained"};
}

Halfcell
check_halfcell(double area, double d1, double d2, double k1, double k2, double production) {
    double g1 = area * k1 / d1, g2 = area * k2 / d2;
    double G = series_conductance(g1, g2);
    return {g1, g2, G, production - G};
}
Balance balance(std::span<const double, 6> sides,
                std::span<const double> source,
                double rated,
                std::span<const double> cells,
                std::span<const double> jumps) {
    Balance r{};
    long double ext = 0, injected = 0, cs = 0, js = 0;
    for (std::size_t a = 0; a < 6; ++a) {
        ext += sides[a];
        if (a < 4)
            r.side_pass[a] = compare(Gate::side, sides[a]);
    }
    for (auto v : source)
        injected += v;
    for (std::size_t c = 0; c < cells.size(); ++c) {
        cs += cells[c];
        if (std::abs(cells[c]) > std::abs(cells[r.argmax]))
            r.argmax = c;
    }
    for (auto v : jumps)
        js += v;
    r.global = static_cast<double>(ext - rated);
    r.external_minus_injected = static_cast<double>(ext - injected);
    r.cell_sum = static_cast<double>(cs);
    r.internal_jump_sum = static_cast<double>(js);
    return r;
}
Error validate(const GridInputV1& g) {
    std::array<std::size_t, 3> n{};
    for (std::size_t a = 0; a < 3; ++a) {
        auto& axis = g.axes[a];
        if (axis.size() < 2)
            return {"validate", "empty axis"};
        n[a] = axis.size() - 1;
        for (std::size_t i = 0; i < axis.size(); ++i)
            if (!std::isfinite(axis[i]) || (i && !(axis[i] > axis[i - 1])))
                return {"validate", "invalid axis"};
    }
    std::size_t count;
    if (auto e = checked_shape(n, count))
        return e;
    for (auto* values : {&g.rhs, &g.x, &g.source, &g.volume}) {
        if (values->size() != count)
            return {"validate", "truncated cell array"};
        for (auto v : *values)
            if (!std::isfinite(v))
                return {"validate", "nonfinite"};
    }
    for (auto v : g.volume)
        if (!(v > 0))
            return {"validate", "nonpositive volume"};
    if (g.tensor_kind.empty() || g.tensor_kind.size() != g.conductivity.size())
        return {"validate", "tensor shape"};
    for (std::size_t q = 0; q < g.tensor_kind.size(); ++q) {
        auto k = g.conductivity[q];
        if (g.tensor_kind[q] > 1)
            return {"validate", "tensor kind"};
        for (auto v : k)
            if (!(v > 0) || !std::isfinite(v))
                return {"validate", "conductivity"};
        if (!g.tensor_kind[q] && (k[0] != k[1] || k[1] != k[2]))
            return {"validate", "scalar tensor mismatch"};
    }
    auto blocks = g.block_id.size();
    if (!blocks || g.tensor.size() != blocks || g.region.size() != blocks ||
        g.bounds.size() != blocks)
        return {"validate", "block shape"};
    std::vector<unsigned char> coverage(count, 0);
    for (std::size_t b = 0; b < blocks; ++b) {
        if (g.block_id[b] != b || g.tensor[b] >= g.tensor_kind.size())
            return {"validate", "block key or tensor reference"};
        auto v = g.bounds[b];
        for (std::size_t a = 0; a < 3; ++a)
            if (v[2 * a] >= v[2 * a + 1] || v[2 * a + 1] > n[a])
                return {"validate", "block bounds"};
        for (std::size_t j = v[2]; j < v[3]; ++j)
            for (std::size_t i = v[0]; i < v[1]; ++i)
                for (std::size_t k = v[4]; k < v[5]; ++k) {
                    auto c = (j * n[0] + i) * n[2] + k;
                    if (coverage[c]++)
                        return {"validate", "block overlap"};
                }
    }
    for (auto v : coverage)
        if (v != 1)
            return {"validate", "block hole"};
    if (!g.cv_dof.empty()) {
        if (g.cv_dof.size() != count)
            return {"validate", "dof shape"};
        for (std::size_t c = 0; c < count; ++c)
            if (g.cv_dof[c] != c)
                return {"validate", "dof mapping"};
    }
    if (g.boundary_cv.size() != g.boundary_side.size())
        return {"validate", "boundary shape"};
    std::pair<std::size_t, std::size_t> previous{};
    for (std::size_t b = 0; b < g.boundary_cv.size(); ++b) {
        auto key = std::pair{g.boundary_cv[b], g.boundary_side[b]};
        if (key.first >= count || key.second < 1 || key.second > 6 || (b && key <= previous))
            return {"validate", "boundary key"};
        previous = key;
    }
    // This structural entry point has no boundary RHS; only homogeneous RHS is checkable.
    for (std::size_t c = 0; c < count; ++c)
        if (g.rhs[c] != g.source[c])
            return {"validate", "rhs/source mismatch (no boundary terms supplied)"};
    return {};
}

SourceMoments
source_moments(double watts, std::array<double, 3> overlap, std::array<double, 3> cv) {
    SourceMoments r{};
    for (std::size_t a = 0; a < 3; ++a) {
        r.geometry[a] = watts * overlap[a];
        r.load[a] = watts * cv[a];
    }
    return r;
}
Error exact_roundtrip(const std::string& input, std::size_t width, ExactValue& out) {
    if (width != 96 || input.size() >= width || input.find('p') == std::string::npos)
        return {"exact", "invalid hexadecimal mirror"};
    char* end = nullptr;
    auto value = std::strtold(input.c_str(), &end);
    if (end != input.c_str() + input.size() || !std::isfinite(value))
        return {"exact", "invalid value"};
    std::array<char, 96> mirror{};
    std::memcpy(mirror.data(), input.data(), input.size());
    char* decoded_end = nullptr;
    auto decoded = std::strtold(mirror.data(), &decoded_end);
    if (decoded != value || decoded_end != mirror.data() + input.size())
        return {"exact", "lossy mirror"};
    std::ostringstream rounded;
    const double binary64 = std::strtod(input.c_str(), nullptr);
    if (!std::isfinite(binary64))
        return {"exact", "binary64 mirror is not finite"};
    rounded << std::hexfloat << binary64;
    // Normalize trailing fractional zeros for the binary64 test reader.
    auto text = rounded.str();
    auto exponent = text.find('p');
    auto dot = text.find('.');
    if (dot == std::string::npos) {
        text.insert(exponent, ".");
        dot = exponent;
        ++exponent;
    }
    text.insert(exponent, 13 - (exponent - dot - 1), '0');
    out = {std::string(mirror.data()), text, width};
    return {};
}
Error probe_hdf5(const std::string& path) {
    H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
    auto file = H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);
    if (file < 0)
        return {"read", "HDF5 open failed"};
    auto status = H5Fclose(file);
    return status < 0 ? Error{"read", "HDF5 close failed"} : Error{};
}
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
