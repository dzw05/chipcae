#include "detail.hpp"

#include <cstdlib>
#include <iostream>

namespace {
using namespace chipcae::mesh::screen_real_trace;
using namespace chipcae::mesh::screen_real_trace::detail;
using chipcae::mesh::Error;

// The import APIs require paths. All snapshots and prospective products live
// in a private sibling directory until the complete run can be published.
struct Staging {
    fs::path path;
    explicit Staging(const fs::path& output) {
        fs::create_directories(output.parent_path());
        auto pattern = (output.parent_path() / ".screen-trace-XXXXXX").string();
        if (!::mkdtemp(pattern.data()))
            integrity("output", "cannot create staging directory");
        path = pattern;
    }
    ~Staging() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Staging(const Staging&) = delete;
    Staging& operator=(const Staging&) = delete;
};

int run(const fs::path& input, const fs::path& output) {
    RunEvidenceV1 cost;
    auto start = Clock::now();
    auto loaded = load_manifest(input);
    cost.load_s = seconds(start);
    if (!loaded)
        throw loaded.error();
    const auto& manifest = loaded.value();
    Staging stage(output);
    std::optional<ProjectionV1> projection;
    if (manifest.missing.empty()) {
        start = Clock::now();
        auto prepared = prepare_inputs(manifest, stage.path);
        cost.import_s = seconds(start);
        if (!prepared)
            throw prepared.error();
        start = Clock::now();
#ifdef SCREEN_TRACE_NATIVE
        auto mapped = map_native_projection(manifest, prepared.value());
#else
        auto mapped = map_projection(manifest, prepared.value());
#endif
        cost.mapping_s = seconds(start);
        if (!mapped)
            throw mapped.error();
        projection.emplace(std::move(mapped.value()));
    }
    auto saved =
        write_evidence(stage.path, output, manifest, projection ? &*projection : nullptr, cost);
    if (!saved)
        throw saved.error();
    std::cout << "UNVERIFIED eligible=false";
    for (const auto& field : manifest.missing)
        std::cout << " missing=" << field;
    std::cout << " input_bytes=" << manifest.input_bytes
              << " exchange_bytes=" << cost.exchange_bytes << " load_s=" << cost.load_s
              << " import_s=" << cost.import_s << " mapping_s=" << cost.mapping_s
              << " write_s=" << cost.write_s << '\n';
    return projection ? 0 : 77;
}
} // namespace

int main(int argc, char** argv) {
    auto start = Clock::now();
    try {
        if (argc != 5 || std::string_view(argv[1]) != "--manifest" ||
            std::string_view(argv[3]) != "--output" || !*argv[2] || !*argv[4])
            invalid("command", "usage: screen-trace-real --manifest FILE --output DIRECTORY");
        auto output = fs::absolute(argv[4]).lexically_normal();
        if (!output.has_filename())
            output = output.parent_path();
        if (output == output.root_path())
            invalid("output", "a dedicated directory is required");
        return run(argv[2], output);
    } catch (const Error& error) {
        std::cerr << "screen-trace-real " << error.path << ": " << error.reason;
    } catch (const std::exception& error) {
        std::cerr << "screen-trace-real INPUT_INVALID " << error.what();
    }
    std::cerr << " wall_s=" << seconds(start) << '\n';
    return 1;
}
