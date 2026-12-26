// Reuse the main product Reader -> grid -> problem -> solve -> save path verbatim.
// product.cpp has no library API. Keep its CLI symbol private to this adapter.
#include "product_adapter.hpp"
#define main chipcae_native_unused_product_main
#include NATIVE_PRODUCT_SOURCE
#undef main
#include <mutex>
#include <sstream>
namespace chipcae::screen::native_v1 {
static_assert(max_input_bytes == max_field_bytes);
namespace {
class Product final : public ParsedProduct {
    Frame frame;
    Problem model;
    Options options;

public:
    explicit Product(std::string bytes) {
        options.max_cells = 1000000;
        Reader in(std::move(bytes));
        frame = grid(in, options.max_cells);
        model = problem(in, frame, options.max_cells);
    }
    std::string solve(const std::filesystem::path& output) override {
        static std::mutex stream_mutex;
        std::lock_guard lock(stream_mutex);
        std::ostringstream csv;
        auto* old = std::cout.rdbuf(csv.rdbuf());
        try {
            run(frame, model, output.c_str(), options);
            std::cout.rdbuf(old);
        } catch (...) {
            std::cout.rdbuf(old);
            throw;
        }
        return csv.str();
    }
};
} // namespace
std::unique_ptr<ParsedProduct> parse_product(std::string bytes) {
    return std::make_unique<Product>(std::move(bytes));
}
} // namespace chipcae::screen::native_v1
