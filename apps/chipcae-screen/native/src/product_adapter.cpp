// Reuse the main product Reader -> grid -> problem -> solve -> save path verbatim.
// product.cpp has no library API. Keep its CLI symbol private to this adapter.
#define main chipcae_native_unused_product_main
#include NATIVE_PRODUCT_SOURCE
#undef main
#include <mutex>
#include <sstream>
namespace chipcae::screen::native_v1 {
std::string solve_product(const std::filesystem::path& input, const std::filesystem::path& output) {
    static std::mutex stream_mutex;
    std::lock_guard lock(stream_mutex);
    std::ostringstream csv;
    auto* old = std::cout.rdbuf(csv.rdbuf());
    try {
        Options options;
        options.max_cells = 1000000;
        run(input.c_str(), output.c_str(), options);
        std::cout.rdbuf(old);
    } catch (...) {
        std::cout.rdbuf(old);
        throw;
    }
    return csv.str();
}
} // namespace chipcae::screen::native_v1
