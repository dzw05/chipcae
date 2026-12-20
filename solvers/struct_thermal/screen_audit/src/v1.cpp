#include "chipcae/solvers/struct_thermal/screen_audit/v1.hpp"

#include <algorithm>
#include <cmath>
#include <hdf5.h>
#include <limits>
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
    if (in.size() != count || out.size() != count || in.data() == out.data())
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
Recovery recover_internal(double a, double b, double u, double v) {
    // Adapted from prototype 32c09f2b audit.cpp: common face, then independent sides.
    const long double f = static_cast<long double>(u) +
                          (static_cast<long double>(v) - u) * b / (static_cast<long double>(a) + b);
    return {
        static_cast<double>(f), static_cast<double>(a * (u - f)), static_cast<double>(b * (v - f))};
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
            (g + h);
        diag = 1 / (1 / g + 1 / h);
        rhs = diag * (ambient - ref);
    }
    return {diag, rhs, static_cast<double>(f), static_cast<double>(g * (x - f))};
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
    if (file < 0)
        return {"write", "exclusive HDF5 create failed"};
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
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
