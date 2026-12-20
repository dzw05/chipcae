#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <sys/resource.h>
using namespace chipcae::solvers::struct_thermal::screen_audit::v1;
int main(int argc, char** argv) {
    try {
        const auto start = std::chrono::steady_clock::now();
        std::array<std::size_t, 3> n{2, 3, 4};
        if (argc >= 4)
            for (std::size_t a = 0; a < 3; ++a)
                n[a] = std::stoull(argv[a + 1]);
        std::size_t count;
        if (auto e = checked_shape(n, count)) {
            std::cerr << e.reason;
            return 2;
        }
        std::array<std::vector<double>, 3> axes, G;
        for (std::size_t a = 0; a < 3; ++a) {
            axes[a].resize(n[a] + 1);
            std::iota(axes[a].begin(), axes[a].end(), 0.);
            G[a].resize(count);
        }
        std::vector<double> zero(count);
        std::vector<StructuredBoundaryV1> boundary;
        for (std::size_t c = 0; c < count; ++c) {
            std::array<std::size_t, 3> p{c / n[2] % n[0], c / (n[0] * n[2]), c % n[2]};
            for (std::size_t a = 0; a < 3; ++a) {
                G[a][c] = p[a] + 1 < n[a] ? 1 : 0;
                if (!p[a])
                    boundary.push_back(
                        {c, static_cast<unsigned char>(2 * a + 1), a == 2 ? 2. : 0., 0.});
                if (p[a] + 1 == n[a])
                    boundary.push_back(
                        {c, static_cast<unsigned char>(2 * a + 2), a == 2 ? 2. / 3. : 0., 0.});
            }
        }
        std::array<BlockV1, 1> blocks{{{0, 0, 0, 0, {0, n[0], 0, n[1], 0, n[2]}}}};
        std::array<TensorV1, 1> tensors{{{0, {1, 1, 1}}}};
        StructuredProductionViewV1 v{{axes[0], axes[1], axes[2]},
                                     {G[0], G[1], G[2]},
                                     blocks,
                                     tensors,
                                     boundary,
                                     zero,
                                     zero,
                                     zero,
                                     300,
                                     300,
                                     300,
                                     1,
                                     0,
                                     {0, 1, 2, 3, 4, 5},
                                     "{\"precision\":\"binary64\",\"sum\":\"compensated\"}",
                                     "{\"pc\":\"none\",\"arrays\":[]}",
                                     "{\"attempt_id\":\"synthetic\"}",
                                     0};
        if (auto e = validate(v)) {
            std::cerr << e.reason;
            return 3;
        }
        StructuredResultV1 r;
        std::size_t faces = 0;
        auto e = replay_and_recover(v, r, [&](const FaceEvidenceV1& f) {
            ++faces;
            if (f.temperature_K != 300 || f.out_lo_W != 0 || f.out_hi_W != 0)
                return Error{"bench", "constant field recovery"};
            return Error{};
        });
        if (e || !r.numerical_comparators_pass || r.eligible || r.status != "UNVERIFIED" ||
            faces !=
                (n[0] + 1) * n[1] * n[2] + n[0] * (n[1] + 1) * n[2] + n[0] * n[1] * (n[2] + 1)) {
            std::cerr << "structured recovery selfcheck failed " << e.reason;
            return 4;
        }
        auto stopped = replay_and_recover(
            v, r, [](const FaceEvidenceV1&) { return Error{"sink", "deliberate stop"}; });
        if (stopped.stage != "sink")
            return 5;
        std::array<SourceBoxV1, 1> patches{{{{0, 0, 0}, {.5, 1, 1}, 4}}};
        std::array<SourceInjectionV1, 1> injection{{{0, 0, 2}}};
        std::size_t intersections = 0;
        auto source_error = source_intersections(
            {axes[0], axes[1], axes[2]}, patches, injection, [&](const SourceIntersectionV1& row) {
                ++intersections;
                if (row.volume_m3 != .5 || row.geometry_moment[0] != .5 || row.load_moment[0] != 1.)
                    return Error{"source", "eccentric geometry/load moment selfcheck"};
                return Error{};
            });
        if (source_error || intersections != 1) {
            std::cerr << source_error.reason;
            return 11;
        }
        std::array<std::vector<double>, 3> prototype_G;
        for (std::size_t a = 0; a < 3; ++a) {
            prototype_G[a].resize(count);
            if (auto err = permute(n, G[a], false, prototype_G[a])) {
                std::cerr << err.reason;
                return 12;
            }
        }
        for (std::size_t i = 0; i < n[0]; ++i)
            for (std::size_t j = 0; j < n[1]; ++j)
                prototype_G[2][(i * n[1] + j) * n[2] + n[2] - 1] = 2. / 3.;
        std::vector<double> bottom(n[0] * n[1], 2.);
        AdaptedPrototypeV1 adapted;
        auto adapter_error = adapt_prototype({"32c09f2b7d41744d7aa95f3cb7c1c9607604b196",
                                              "prototype-ijk/1",
                                              n,
                                              {prototype_G[0], prototype_G[1], prototype_G[2]},
                                              bottom,
                                              zero,
                                              zero,
                                              zero,
                                              300,
                                              300},
                                             adapted);
        if (adapter_error || adapted.eligible || adapted.missing.size() != 2 || adapted.G != G ||
            adapted.boundary.size() != boundary.size()) {
            std::cerr << adapter_error.reason;
            return 13;
        }
        std::string canonical;
        auto canonical_error = canonical_digest("operator", "{\"b\":0.000001,\"a\":1}", canonical);
        if (canonical_error ||
            canonical != "fda1a57f1215192e7190d1e5d2ab0fe5e354f94499fc97e405d28491fb99316a") {
            std::cerr << "canonical digest known vector";
            return 14;
        }
        auto duplicate_error = canonical_digest("operator", "{\"a\":1,\"a\":2}", canonical);
        if (!duplicate_error)
            return 15;
        const auto path = argc >= 5 ? std::filesystem::path(argv[4])
                                    : std::filesystem::path("structured-bench.h5");
        Error failure;
        auto sink = make_hdf5_sink(path.string(), 4096, failure);
        if (!sink) {
            std::cerr << failure.reason;
            return 6;
        }
        std::vector<LogicalArrayV1> manifest;
        e = write_audit(v, *sink, r, manifest);
        if (e) {
            std::cerr << e.stage << ": " << e.reason;
            return 7;
        }
        sink.reset();
        if (manifest.empty())
            return 8;
        for (const auto& a : manifest)
            if (a.sha256.size() != 64)
                return 9;
        struct rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        std::cout << "{\"synthetic_only\":true,\"eligible\":false,\"cells\":" << count
                  << ",\"faces\":" << faces << ",\"arrays\":" << manifest.size() << ",\"wall_s\":"
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                  << ",\"peak_rss_bytes\":" << usage.ru_maxrss * 1024
                  << ",\"exchange_bytes\":" << std::filesystem::file_size(path) << "}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what();
        return 10;
    }
}
