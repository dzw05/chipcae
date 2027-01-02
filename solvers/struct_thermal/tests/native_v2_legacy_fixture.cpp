// Exercise the actual private Reader and product run path.
#define main struct_thermal_product_main
#include "../src/product.cpp"
#undef main

int main(int argc, char** argv) try {
    require(argc == 3, "expected input output");
    std::cout << std::setprecision(17);
    run(argv[1], argv[2], Options{});
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
