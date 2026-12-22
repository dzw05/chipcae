#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <bit>
#include <cmath>
#include <cstring>
#include <numeric>
#include <sstream>
#include <type_traits>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
namespace {
template <class T>
std::vector<std::byte> little(std::span<const T> values) {
    std::vector<std::byte> bytes(values.size() * sizeof(T));
    for (std::size_t i = 0; i < values.size(); ++i) {
        auto representation = std::bit_cast<std::array<std::byte, sizeof(T)>>(values[i]);
        for (std::size_t j = 0; j < sizeof(T); ++j)
            bytes[i * sizeof(T) + j] =
                representation[std::endian::native == std::endian::little ? j : sizeof(T) - 1 - j];
    }
    return bytes;
}
template <class T>
Error column(AuditSinkV1& sink, const std::string& path, std::span<const T> values) {
    if constexpr (std::is_same_v<T, double>)
        for (double value : values)
            if (!std::isfinite(value))
                return {"write", "nonfinite numeric column"};
    const std::array<std::size_t, 1> shape{values.size()};
    const std::string dtype = std::is_same_v<T, double> ? "f8" : sizeof(T) == 1 ? "u1" : "i8";
    if (auto e = sink.begin(path, dtype, shape))
        return e;
    constexpr std::size_t chunk = 4096;
    for (std::size_t offset = 0; offset < values.size(); offset += chunk) {
        auto bytes = little(values.subspan(offset, std::min(chunk, values.size() - offset)));
        if (auto e = sink.write(path, offset, bytes))
            return e;
    }
    return {};
}
} // namespace
Error write_audit(const StructuredProductionViewV1& v,
                  AuditSinkV1& sink,
                  StructuredResultV1& result,
                  std::vector<LogicalArrayV1>& manifest) {
    if (auto e = validate(v))
        return e;
    const char* axes[] = {"/struct/x_m", "/struct/y_m", "/struct/z_m"};
    const char* G[] = {"/struct/gx_W_K", "/struct/gy_W_K", "/struct/gz_W_K"};
    for (std::size_t a = 0; a < 3; ++a) {
        if (auto e = column(sink, axes[a], v.axes[a]))
            return e;
        if (auto e = column(sink, G[a], v.G[a]))
            return e;
    }
    for (const auto& item : std::array<std::pair<const char*, std::span<const double>>, 3>{
             {{"/eq/rhs_W", v.rhs}, {"/eq/x_K", v.x}, {"/cv/source_W", v.source}}})
        if (auto e = column(sink, item.first, item.second))
            return e;
    std::array<double, 1> reference{v.reference_K};
    if (auto e = column(sink, "/eq/reference_K", std::span<const double>(reference)))
        return e;
    std::vector<std::int64_t> ids(v.x.size());
    for (std::size_t c = 0; c < ids.size(); ++c)
        ids[c] = static_cast<std::int64_t>(c);
    for (const auto* name : {"/struct/cv_dof", "/struct/dof_cv"})
        if (auto e = column(sink, name, std::span<const std::int64_t>(ids)))
            return e;
    const char* block_paths[] = {"/struct/block_id",
                                 "/struct/block_region",
                                 "/struct/block_tensor",
                                 "/struct/block_source_id"};
    for (std::size_t field = 0; field < 4; ++field) {
        ids.resize(v.blocks.size());
        for (std::size_t b = 0; b < v.blocks.size(); ++b) {
            const auto& x = v.blocks[b];
            const std::array<std::int64_t, 4> row{x.id, x.region, x.tensor, x.source_id};
            ids[b] = row[field];
        }
        if (auto e = column(sink, block_paths[field], std::span<const std::int64_t>(ids)))
            return e;
    }
    std::array<std::size_t, 2> bounds_shape{v.blocks.size(), 6};
    if (auto e = sink.begin("/struct/block_bounds", "i8", bounds_shape))
        return e;
    for (std::size_t b = 0; b < v.blocks.size(); ++b) {
        std::array<std::int64_t, 6> row{};
        for (std::size_t a = 0; a < 6; ++a)
            row[a] = static_cast<std::int64_t>(v.blocks[b].bounds[a]);
        auto bytes = little(std::span<const std::int64_t>(row));
        if (auto e = sink.write("/struct/block_bounds", b * 6, bytes))
            return e;
    }
    std::vector<unsigned char> kinds;
    for (auto t : v.tensors)
        kinds.push_back(t.kind);
    if (auto e = column(sink, "/struct/tensor_kind", std::span<const unsigned char>(kinds)))
        return e;
    std::array<std::size_t, 2> tensor_shape{v.tensors.size(), 3};
    if (auto e = sink.begin("/struct/tensor_diag_W_mK", "f8", tensor_shape))
        return e;
    for (std::size_t q = 0; q < v.tensors.size(); ++q) {
        auto bytes = little(std::span<const double>(v.tensors[q].k));
        if (auto e = sink.write("/struct/tensor_diag_W_mK", q * 3, bytes))
            return e;
    }
    ids.resize(v.boundary.size());
    kinds.resize(v.boundary.size());
    std::vector<double> diag(v.boundary.size()), rhs(v.boundary.size());
    for (std::size_t b = 0; b < v.boundary.size(); ++b) {
        auto x = v.boundary[b];
        ids[b] = static_cast<std::int64_t>(x.cv);
        kinds[b] = x.side;
        diag[b] = x.diag;
        rhs[b] = x.rhs;
    }
    if (auto e = column(sink, "/struct/boundary_cv", std::span<const std::int64_t>(ids)))
        return e;
    if (auto e = column(sink, "/struct/boundary_side", std::span<const unsigned char>(kinds)))
        return e;
    if (auto e = column(sink, "/struct/boundary_diag_W_K", std::span<const double>(diag)))
        return e;
    if (auto e = column(sink, "/struct/boundary_rhs_W", std::span<const double>(rhs)))
        return e;
    if (auto e = sink.text("/struct/order", v.order_json))
        return e;
    if (auto e = sink.text("/struct/mg", v.mg_json))
        return e;
    if (auto e = sink.text("/diagnostic/binding", v.binding_json))
        return e;
    if (auto e =
            sink.text("/diagnostic/eligibility",
                      "{\"eligible\":false,\"status\":\"UNVERIFIED\",\"owner\":\"Zhiwei\","
                      "\"reason\":\"external dual method signatures, source intersection originals "
                      "and original precision provenance require independent delivery\"}"))
        return e;
    auto n = std::array<std::size_t, 3>{
        v.axes[0].size() - 1, v.axes[1].size() - 1, v.axes[2].size() - 1};
    std::size_t count = 0, internal = 0;
    if (auto e = enumerate(n, [&](const Face& f) {
            ++count;
            internal += f.hi >= 0;
            return Error{};
        }))
        return e;
    const std::array<std::size_t, 1> face_shape{count}, internal_shape{internal};
    for (const auto* name : {"/face/lo", "/face/hi"})
        if (auto e = sink.begin(name, "i8", face_shape))
            return e;
    if (auto e = sink.begin("/face/side", "u1", face_shape))
        return e;
    for (const auto* name : {"/face/area_m2",
                             "/face/T_face_K",
                             "/face/out_lo_W",
                             "/diagnostic/g1",
                             "/diagnostic/g2",
                             "/diagnostic/production_G",
                             "/diagnostic/independent_G",
                             "/diagnostic/G_difference",
                             "/diagnostic/boundary_diag_difference",
                             "/diagnostic/boundary_rhs_difference",
                             "/diagnostic/jump_W"})
        if (auto e = sink.begin(name, "f8", face_shape))
            return e;
    std::array<std::size_t, 2> vector_shape{count, 3};
    for (const auto* name : {"/face/centroid_m", "/face/normal"})
        if (auto e = sink.begin(name, "f8", vector_shape))
            return e;
    if (internal) {
        if (auto e = sink.begin("/face/internal", "i8", internal_shape))
            return e;
        if (auto e = sink.begin("/face/out_hi_W", "f8", internal_shape))
            return e;
    }
    for (const auto* name : {"/exact/face/T_face_K", "/exact/face/out_lo_W"})
        if (auto e = sink.begin(name, "ascii96", face_shape))
            return e;
    if (internal)
        if (auto e = sink.begin("/exact/face/out_hi_W", "ascii96", internal_shape))
            return e;
    if (auto e = sink.text(
            "/diagnostic/exact_paths",
            internal
                ? "[\"/exact/face/T_face_K\",\"/exact/face/out_hi_W\",\"/exact/face/out_lo_W\"]"
                : "[\"/exact/face/T_face_K\",\"/exact/face/out_lo_W\"]"))
        return e;
    if (auto e = sink.text("/diagnostic/boundary_jump_semantics", "not applicable; always zero"))
        return e;
    std::size_t face_id = 0, internal_id = 0;
    auto error = replay_and_recover(v, result, [&](const FaceEvidenceV1& f) {
        auto put =
            [&]<class T>(const std::string& path, std::size_t offset, std::span<const T> values) {
                auto bytes = little(values);
                return sink.write(path, offset, bytes);
            };
        std::array<std::int64_t, 1> lo{static_cast<std::int64_t>(f.face.lo)},
            hi{static_cast<std::int64_t>(f.face.hi)};
        std::array<unsigned char, 1> side{static_cast<unsigned char>(f.face.side)};
        if (auto e = put("/face/lo", face_id, std::span<const std::int64_t>(lo)))
            return e;
        if (auto e = put("/face/hi", face_id, std::span<const std::int64_t>(hi)))
            return e;
        if (auto e = put("/face/side", face_id, std::span<const unsigned char>(side)))
            return e;
        const std::array<std::pair<const char*, double>, 11> columns{
            {{"/face/area_m2", f.area},
             {"/face/T_face_K", f.temperature_K},
             {"/face/out_lo_W", f.out_lo_W},
             {"/diagnostic/g1", f.g1},
             {"/diagnostic/g2", f.g2},
             {"/diagnostic/production_G", f.production_G},
             {"/diagnostic/independent_G", f.independent_G},
             {"/diagnostic/G_difference", f.G_difference},
             {"/diagnostic/boundary_diag_difference", f.boundary_diag_difference},
             {"/diagnostic/boundary_rhs_difference", f.boundary_rhs_difference},
             {"/diagnostic/jump_W", f.face.hi >= 0 ? f.out_lo_W + f.out_hi_W : 0}}};
        for (std::size_t c = 0; c < columns.size(); ++c) {
            std::array<double, 1> value{columns[c].second};
            if (auto e = put(columns[c].first, face_id, std::span<const double>(value)))
                return e;
        }
        if (auto e = put("/face/centroid_m", face_id * 3, std::span<const double>(f.centroid)))
            return e;
        if (auto e = put("/face/normal", face_id * 3, std::span<const double>(f.normal)))
            return e;
        if (f.face.hi >= 0) {
            std::array<std::int64_t, 1> id{static_cast<std::int64_t>(face_id)};
            std::array<double, 1> value{f.out_hi_W};
            if (auto e = put("/face/internal", internal_id, std::span<const std::int64_t>(id)))
                return e;
            if (auto e = put("/face/out_hi_W", internal_id, std::span<const double>(value)))
                return e;
            ++internal_id;
        }
        auto exact = [&](const char* path, std::size_t index, long double value) {
            std::ostringstream stream;
            stream << std::hexfloat << value;
            auto text = stream.str();
            if (text.size() >= 96)
                return Error{"exact", "mirror width overflow"};
            std::array<std::byte, 96> bytes{};
            std::memcpy(bytes.data(), text.data(), text.size());
            return sink.write(path, index, bytes);
        };
        if (auto e = exact("/exact/face/T_face_K", face_id, f.exact_temperature))
            return e;
        if (auto e = exact("/exact/face/out_lo_W", face_id, f.exact_lo))
            return e;
        if (f.face.hi >= 0)
            if (auto e = exact("/exact/face/out_hi_W", internal_id - 1, f.exact_hi))
                return e;
        ++face_id;
        return Error{};
    });
    if (error)
        return error;
    if (auto e = column(sink, "/cv/balance_W", std::span<const double>(result.cell_balance)))
        return e;
    if (auto e = column(sink, "/diagnostic/residual_W", std::span<const double>(result.residual)))
        return e;
    if (auto e = column(sink, "/balance/side_W", std::span<const double>(result.side_W)))
        return e;
    std::vector<double> temperature(v.x.size()), density(v.x.size());
    std::vector<std::int64_t> regions(v.x.size()), parts(v.x.size()), offsets(v.x.size() + 1);
    std::array<std::size_t, 2> cv_vectors{v.x.size(), 3};
    if (auto e = sink.begin("/cv/centroid_m", "f8", cv_vectors))
        return e;
    if (auto e = sink.begin("/cv/moment_Wm", "f8", cv_vectors))
        return e;
    for (std::size_t c = 0; c < v.x.size(); ++c) {
        std::array<std::size_t, 3> p{c / n[2] % n[0], c / (n[0] * n[2]), c % n[2]};
        std::array<double, 3> center{}, moment{};
        for (std::size_t a = 0; a < 3; ++a) {
            auto lo = v.axes[a][p[a]], hi = v.axes[a][p[a] + 1];
            center[a] = std::midpoint(lo, hi);
            moment[a] = v.source[c] * center[a];
            if (!std::isfinite(center[a]) || !std::isfinite(moment[a]))
                return {"write", "nonfinite derived CV geometry or moment"};
        }
        for (const auto& block : v.blocks)
            if (p[0] >= block.bounds[0] && p[0] < block.bounds[1] && p[1] >= block.bounds[2] &&
                p[1] < block.bounds[3] && p[2] >= block.bounds[4] && p[2] < block.bounds[5])
                regions[c] = block.region;
        temperature[c] = v.x[c] + v.reference_K;
        density[c] = v.source[c] / v.volume_m3[c];
        if (!std::isfinite(temperature[c]) || !std::isfinite(density[c]))
            return {"write", "nonfinite derived CV temperature or density"};
        parts[c] = static_cast<std::int64_t>(c);
        offsets[c] = static_cast<std::int64_t>(c);
        auto bytes = little(std::span<const double>(center));
        if (auto e = sink.write("/cv/centroid_m", c * 3, bytes))
            return e;
        bytes = little(std::span<const double>(moment));
        if (auto e = sink.write("/cv/moment_Wm", c * 3, bytes))
            return e;
    }
    offsets.back() = static_cast<std::int64_t>(v.x.size());
    if (auto e = column(sink, "/cv/volume_m3", v.volume_m3))
        return e;
    if (auto e = column(sink, "/cv/T_cell_K", std::span<const double>(temperature)))
        return e;
    if (auto e = column(sink, "/cv/q_vol_W_m3", std::span<const double>(density)))
        return e;
    if (auto e = column(sink, "/cv/native_region_id", std::span<const std::int64_t>(regions)))
        return e;
    if (auto e = column(sink, "/cv/part", std::span<const std::int64_t>(parts)))
        return e;
    if (auto e = column(sink, "/cv/part_off", std::span<const std::int64_t>(offsets)))
        return e;
    double external = 0;
    for (auto w : result.side_W)
        external += w;
    const std::array<std::pair<const char*, double>, 8> scalars{
        {{"/balance/input_W", v.rated_W},
         {"/balance/external_W", external},
         {"/balance/global_W", result.global_W},
         {"/balance/external_minus_injected_W", result.external_minus_injected_W},
         {"/balance/cell_sum_W", result.cell_sum_W},
         {"/balance/internal_jump_sum_W", result.internal_jump_sum_W},
         {"/balance/max_cell_abs_W", std::abs(result.cell_balance[result.argmax_cv])},
         {"/diagnostic/residual_relative", result.residual_relative}}};
    for (const auto& [name, value] : scalars) {
        std::array<double, 1> row{value};
        if (auto e = column(sink, name, std::span<const double>(row)))
            return e;
    }
    for (const auto& [path, value] : std::array<std::pair<const char*, std::int64_t>, 2>{
             {{"/diagnostic/native_exit", v.native_exit},
              {"/diagnostic/numerical_comparators_pass", result.numerical_comparators_pass}}}) {
        const std::array<std::int64_t, 1> row{value};
        if (auto e = column(sink, path, std::span<const std::int64_t>(row)))
            return e;
    }
    std::array<std::int64_t, 1> argmax{static_cast<std::int64_t>(result.argmax_cv)};
    if (auto e = column(sink, "/balance/argmax_cv", std::span<const std::int64_t>(argmax)))
        return e;
    for (const auto& a : v.raw_arrays) {
        if (auto e = sink.begin(a.path, a.dtype, a.shape))
            return e;
        const std::size_t width = a.dtype == "u1" ? 1 : a.dtype == "ascii96" ? 96 : 8;
        constexpr std::size_t chunk = 4096;
        for (std::size_t offset = 0; offset < a.little_endian_bytes.size() / width;
             offset += chunk) {
            auto size = std::min(chunk, a.little_endian_bytes.size() / width - offset);
            if (auto e = sink.write(
                    a.path, offset, a.little_endian_bytes.subspan(offset * width, size * width)))
                return e;
        }
    }
    return sink.finish(manifest);
}
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
