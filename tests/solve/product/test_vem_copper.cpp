#ifdef CHIPCAE_RESTART_BOUNDARY_TEST
#include "restart_boundary.hpp"
#endif
#ifdef CHIPCAE_FEM_TEST_HOOKS
#include "restart_proof.hpp"
#endif
#include "chipcae/solve/mixture.hpp"
#include "fvm_test_util.hpp"
#include "product_copper.hpp"
#include "product_k2_stress.hpp"
#include "product_pipeline.hpp"
#include "vem_prism.hpp"
#include "vem_prism_k2.hpp"
#include "vertical_mixing.hpp"

#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sys/resource.h>
#include <unistd.h>

using namespace fvm_test;
namespace pf = chipcae::solvers::fem::product;
namespace app = chipcae::solve;
namespace {
// Exercise the public solve path; sequence follows this test's fixed fixture order.
auto restart_regression_solve(const fv::FvGrid& grid,
                              const fv::ThermalResult& thermal,
                              const pf::Problem& problem) {
    static int solve_index = 0;
    const int index = ++solve_index;
    auto solved = pf::solve(grid, thermal, problem);
    // Continuation evidence comes from the paired budget 0/3 test target.
    constexpr std::array<std::array<int, 3>, 10> restarts{{{44, 74, 76},
                                                           {45, 71, 74},
                                                           {46, 84, 86},
                                                           {47, 79, 84},
                                                           {48, 74, 76},
                                                           {49, 78, 79},
                                                           {50, 84, 86},
                                                           {51, 85, 89},
                                                           {52, 10, 11},
                                                           {57, 10, 11}}};
#ifdef CHIPCAE_FEM_TEST_HOOKS
    if (index == 44)
        restart_proof::paired(grid, thermal, problem, "copper-44");
#endif
    for (const auto& expected : restarts) {
        if (index != expected[0])
            continue;
        require(static_cast<bool>(solved), "restart regression public solve succeeds");
        const auto& r = solved.value();
        const double ratio = r.residual_norm / r.rhs_norm;
        std::cout << std::setprecision(17) << "RESTART_RESULT index=" << index
                  << " iterations=" << r.iterations << " true_ratio=" << ratio
                  << " reason=" << r.reason << '\n';
        require(r.reason > 0, "restart regression positive reason");
        require(std::isfinite(ratio) && ratio <= 1e-11, "restart true residual <= rtol_eff");
    }
    return solved;
}
// tests/solve/product/test_thermoelastic.cpp:9, unchanged acceptance gates.
constexpr double kPatchDoor = 2e-8, kResidualDoor = 1e-7;
constexpr double kRelativeDoor = 1e-12, kRise = 3;

app::Material base_material() {
    app::Material m;
    m.id = "synthetic";
    m.E = 2;
    m.nu = .2;
    m.alpha = .01;
    return m;
}
app::Material metal_material() {
    auto m = base_material();
    m.id = "metal";
    m.E = 12;
    m.nu = .3;
    m.alpha = .002;
    return m;
}
app::RunInputs inputs(const mesh::HexMeshArrays& arrays, bool copper) {
    app::RunInputs in;
    in.linear.preconditioner = "gamg";
    in.materials.emplace("synthetic", base_material());
    in.materials.emplace("metal", metal_material());
    for (const auto& entry : arrays.attr_table.entries) {
        mesh::Layer layer;
        layer.name = entry.layer;
        layer.material = "synthetic";
        if (copper) {
            layer.copper.emplace();
            layer.copper->metal = "metal";
        }
        in.stack.layers.push_back(layer);
    }
    return in;
}
fv::ThermalResult heat(const fv::FvGrid& grid) {
    fv::ThermalResult t;
    t.T_cell.assign(grid.cv_volume.size(), kRise);
    t.T_face.assign(grid.faces.size(), kRise);
    return t;
}
pf::Problem block(const mesh::HexMeshArrays& arrays, const fv::FvGrid& grid, pf::Kind kind) {
    auto p = app::product::problem(inputs(arrays, false), arrays, nullptr, grid);
    for (auto& c : p.cells)
        c.kind = kind;
    return p;
}
double maximum(std::span<const double> v) {
    double result = 0;
    for (double x : v)
        result = std::max(result, std::abs(x));
    return result;
}
void relative(std::span<const double> got,
              std::span<const double> want,
              const std::string& context) {
    require(got.size() == want.size(), context + ": vector size");
    const double scale = maximum(want);
    require(scale > 0, context + ": nonzero reference");
    double error = 0;
    for (std::size_t i = 0; i < got.size(); ++i) {
        require(std::isfinite(got[i]) && std::isfinite(want[i]), context + ": finite entries");
        error = std::max(error, std::abs(got[i] - want[i]));
    }
    near(error, 0, kRelativeDoor * scale, 0, context);
}
template <class Result>
std::vector<std::uint64_t> bits(const Result& r) {
    std::vector<std::uint64_t> out{r.displacement.size(), r.temperature.size()};
    for (const auto* values : {&r.displacement, &r.temperature})
        for (double value : *values)
            out.push_back(std::bit_cast<std::uint64_t>(value));
    return out;
}
std::vector<std::uint64_t> no_c_bits(pf::Kind kind) {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "baseline grid");
    const auto p = block(arrays, grid, kind);
    for (const auto& c : p.cells)
        require(!c.material.C, "baseline exercises the absent-C path");
    return bits(take(restart_regression_solve(grid, heat(grid), p), "no-C baseline solve"));
}
// Captured no-C result artifact from scalar commit 396d7464, cube(2), inputs/heat above.
// GCC 14.2.0, Linux x86_64, Release (-O3 -DNDEBUG), single-threaded BLAS/PETSc.
// Original decimal uint64 stream (lengths, displacement bits, temperature bits), SHA-256:
// d4f51ad9be3d3051cf888ee8595b936ae21427fe14fabb3f82981f03d948e2b7.
// Reproduce with test-first commit 24808586 (parent: scalar 396d7464), configured
// as a Release build in "$build" with the toolchain above:
//   cmake --build "$build" --target chipcae_test_product_vem_copper --parallel 2
//   export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1
//   export CHIPCAE_VEM_COPPER_BASELINE="$build/vem-copper-no-c.bits"
//   export CHIPCAE_VEM_COPPER_BASELINE_MODE=write
//   "$build/solvers/fem/chipcae_test_product_vem_copper"
//   sha256sum "$CHIPCAE_VEM_COPPER_BASELINE"
// The output path must not exist; use the historical commit, not the changed solver.
// Temperature bits are constant per kind and stored losslessly as a value/count pair.
// These are captured expectations, never regenerated from the solver under test.
struct NoCBaseline {
    std::span<const std::uint64_t> displacement;
    std::size_t temperature_count;
    std::uint64_t temperature_bits;
};
NoCBaseline captured_no_c_baseline(pf::Kind kind) {
    switch (kind) {
    case pf::Kind::Hex27: {
        static constexpr std::array<std::uint64_t, 375> displacement{{
            0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
            0x3f7eb851eb851e89ULL, 0x3d0f3209e3f55f76ULL, 0x3d06146885a579c2ULL,
            0x3f8eb851eb850a1bULL, 0x3d14001328305d6dULL, 0x3d0e60d75a8b32c2ULL,
            0xbd079c5f8c6f3cb9ULL, 0x3f7eb851eb854493ULL, 0x3d0fa4518c9ccbb0ULL,
            0x3f7eb851eb84e3eaULL, 0x3f7eb851eb856e1cULL, 0x3d10016252f791d0ULL,
            0x3f8eb851eb84ff36ULL, 0x3f7eb851eb857f22ULL, 0x3d15448ff78e5661ULL,
            0xbd1772cb92854a09ULL, 0x3f8eb851eb8538abULL, 0x3d1182f243d3370aULL,
            0x3f7eb851eb84ba2dULL, 0x3f8eb851eb853e9bULL, 0x3d136dffb692b0caULL,
            0x3f8eb851eb84f08aULL, 0x3f8eb851eb8544a9ULL, 0x3cfea342f2e07a73ULL,
            0xbcc70e77337b53a9ULL, 0x3cfc6e4753854db9ULL, 0x3f7eb851eb8574a9ULL,
            0x3f7eb851eb850ac7ULL, 0x3d10d25255616528ULL, 0x3f7eb851eb857dd7ULL,
            0x3f8eb851eb8505feULL, 0x3d19ded5e3f2da29ULL, 0x3f7eb851eb858d96ULL,
            0xbd08460777740649ULL, 0x3f7eb851eb854a2dULL, 0x3f7eb851eb856d9bULL,
            0x3f7eb851eb84e72bULL, 0x3f7eb851eb856b74ULL, 0x3f7eb851eb856aceULL,
            0x3f8eb851eb84fc6aULL, 0x3f7eb851eb858097ULL, 0x3f7eb851eb85777fULL,
            0xbd1540a0f25f0e5eULL, 0x3f8eb851eb853f44ULL, 0x3f7eb851eb855c0aULL,
            0x3f7eb851eb84cb98ULL, 0x3f8eb851eb854595ULL, 0x3f7eb851eb8558fcULL,
            0x3f8eb851eb84f1c0ULL, 0x3f8eb851eb854eddULL, 0x3f7eb851eb8565efULL,
            0xbd0a9e2943d4d85fULL, 0x3d089e0d80840ca2ULL, 0x3f8eb851eb854899ULL,
            0x3f7eb851eb84f180ULL, 0x3d178d5542454ae4ULL, 0x3f8eb851eb855368ULL,
            0x3f8eb851eb850b8dULL, 0x3d130b6e69f00007ULL, 0x3f8eb851eb854a53ULL,
            0xbd0faad732308467ULL, 0x3f7eb851eb855dd7ULL, 0x3f8eb851eb854185ULL,
            0x3f7eb851eb84e5c0ULL, 0x3f7eb851eb8579c0ULL, 0x3f8eb851eb8544deULL,
            0x3f8eb851eb84fd99ULL, 0x3f7eb851eb859a74ULL, 0x3f8eb851eb85453eULL,
            0xbd1a1e0696e8bd4aULL, 0x3f8eb851eb853edbULL, 0x3f8eb851eb85376dULL,
            0x3f7eb851eb84dbbfULL, 0x3f8eb851eb854a8bULL, 0x3f8eb851eb85393aULL,
            0x3f8eb851eb84fbb5ULL, 0x3f8eb851eb85531dULL, 0x3f8eb851eb853cc1ULL,
            0xbd0febc3e35cdc0eULL, 0x3d192fd9ed347008ULL, 0x3f970a3d70a4006fULL,
            0x3f7eb851eb84e354ULL, 0x3d1f7689f5fbbcd7ULL, 0x3f970a3d70a3f373ULL,
            0x3f8eb851eb84fc0aULL, 0x3d1ff304efd2becfULL, 0x3f970a3d70a3ef94ULL,
            0xbd108201d155a814ULL, 0x3f7eb851eb858d4eULL, 0x3f970a3d70a3ec0eULL,
            0x3f7eb851eb84d9b6ULL, 0x3f7eb851eb8594c9ULL, 0x3f970a3d70a3e8c6ULL,
            0x3f8eb851eb84fa90ULL, 0x3f7eb851eb859b4cULL, 0x3f970a3d70a3e8a3ULL,
            0xbd138c6d6adbf05bULL, 0x3f8eb851eb85442bULL, 0x3f970a3d70a3e666ULL,
            0x3f7eb851eb84d13aULL, 0x3f8eb851eb855315ULL, 0x3f970a3d70a3e5a9ULL,
            0x3f8eb851eb84f418ULL, 0x3f8eb851eb855d4cULL, 0x3f970a3d70a3e80fULL,
            0xbcf3691431036b94ULL, 0x3d258f166bae68e2ULL, 0x3f9eb851eb853aeeULL,
            0x3f7eb851eb84f455ULL, 0x3d22ffd4c1f75555ULL, 0x3f9eb851eb85375fULL,
            0x3f8eb851eb84fc8fULL, 0x3d1b59d0d5348688ULL, 0x3f9eb851eb8535b7ULL,
            0xbd05b9e46d2f0b11ULL, 0x3f7eb851eb85b23cULL, 0x3f9eb851eb853798ULL,
            0x3f7eb851eb84f671ULL, 0x3f7eb851eb85bffaULL, 0x3f9eb851eb8532e4ULL,
            0x3f8eb851eb84f935ULL, 0x3f7eb851eb85a57aULL, 0x3f9eb851eb8530abULL,
            0xbd180c82ecd0daa0ULL, 0x3f8eb851eb855084ULL, 0x3f9eb851eb85307cULL,
            0x3f7eb851eb84ced9ULL, 0x3f8eb851eb8560afULL, 0x3f9eb851eb852a73ULL,
            0x3f8eb851eb84f145ULL, 0x3f8eb851eb85636fULL, 0x3f9eb851eb853738ULL,
            0x3f970a3d70a3c435ULL, 0x3d1548289e56cc57ULL, 0x3d17fdc541e80c42ULL,
            0x3f9eb851eb84ef0dULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
            0x3f970a3d70a3bdbdULL, 0x3f7eb851eb857ae7ULL, 0x3d153baecd8bf6b3ULL,
            0x3f9eb851eb84f4bdULL, 0x3f7eb851eb857ebbULL, 0x3d04e8ea1e6ceb79ULL,
            0x3f970a3d70a3bc28ULL, 0x3f8eb851eb854bccULL, 0x3d0d6fc8de690a09ULL,
            0x3f9eb851eb850508ULL, 0x3f8eb851eb854e91ULL, 0x3cc7298690b81b27ULL,
            0x3f970a3d70a3c5e5ULL, 0x3d1addfe73d956eaULL, 0x3f7eb851eb858202ULL,
            0x3f9eb851eb8503b6ULL, 0x3d18074f382f0465ULL, 0x3f7eb851eb857208ULL,
            0x3f970a3d70a3c421ULL, 0x3f7eb851eb858f8fULL, 0x3f7eb851eb85774bULL,
            0x3f9eb851eb850afeULL, 0x3f7eb851eb85935cULL, 0x3f7eb851eb855675ULL,
            0x3f970a3d70a3bf2bULL, 0x3f8eb851eb85543fULL, 0x3f7eb851eb8560fcULL,
            0x3f9eb851eb850698ULL, 0x3f8eb851eb855a85ULL, 0x3f7eb851eb854c1aULL,
            0x3f970a3d70a3cb93ULL, 0x3d20b81871553728ULL, 0x3f8eb851eb85582dULL,
            0x3f9eb851eb851a3bULL, 0x3d2109e947a97e84ULL, 0x3f8eb851eb854cedULL,
            0x3f970a3d70a3c734ULL, 0x3f7eb851eb8597d2ULL, 0x3f8eb851eb854973ULL,
            0x3f9eb851eb850cc2ULL, 0x3f7eb851eb85ad46ULL, 0x3f8eb851eb854c2fULL,
            0x3f970a3d70a3c481ULL, 0x3f8eb851eb855e23ULL, 0x3f8eb851eb853e2dULL,
            0x3f9eb851eb8514e3ULL, 0x3f8eb851eb8567f8ULL, 0x3f8eb851eb853f09ULL,
            0x3f970a3d70a3c785ULL, 0x3d1e9076ec08214aULL, 0x3f970a3d70a3ef5eULL,
            0x3f9eb851eb8515c8ULL, 0x3d2380b760b2c852ULL, 0x3f970a3d70a3fdd3ULL,
            0x3f970a3d70a3c348ULL, 0x3f7eb851eb85a241ULL, 0x3f970a3d70a3ec88ULL,
            0x3f9eb851eb85096aULL, 0x3f7eb851eb85c784ULL, 0x3f970a3d70a3f3b8ULL,
            0x3f970a3d70a3c339ULL, 0x3f8eb851eb8564f4ULL, 0x3f970a3d70a3ea28ULL,
            0x3f9eb851eb850844ULL, 0x3f8eb851eb855ef0ULL, 0x3f970a3d70a3f24aULL,
            0x3f970a3d70a3bf99ULL, 0x3d18ce084c6c01cbULL, 0x3f9eb851eb853463ULL,
            0x3f9eb851eb85087bULL, 0x3d2b8bfcc342d128ULL, 0x3f9eb851eb852cdbULL,
            0x3f970a3d70a3b6e9ULL, 0x3f7eb851eb85abf9ULL, 0x3f9eb851eb853532ULL,
            0x3f9eb851eb84fb72ULL, 0x3f7eb851eb85a7b0ULL, 0x3f9eb851eb8541cbULL,
            0x3f970a3d70a3bb8dULL, 0x3f8eb851eb856410ULL, 0x3f9eb851eb85324bULL,
            0x3f9eb851eb850010ULL, 0x3f8eb851eb856cdbULL, 0x3f9eb851eb8534c0ULL,
            0xbd19d8cbe9aaf94eULL, 0x3f970a3d70a3ee33ULL, 0x3cd540f6c88bc11fULL,
            0x3f7eb851eb84c0f7ULL, 0x3f970a3d70a3ea1aULL, 0x3d06d5934157c095ULL,
            0x3f8eb851eb84e7abULL, 0x3f970a3d70a3eddfULL, 0x3d0d3759b01c97b5ULL,
            0xbd23592d37061e49ULL, 0x3f9eb851eb8537feULL, 0x0000000000000000ULL,
            0x3f7eb851eb84cffdULL, 0x3f9eb851eb852fd5ULL, 0x3cf82c411816597bULL,
            0x3f8eb851eb84de5dULL, 0x3f9eb851eb8534b6ULL, 0x3cfbb7bad2d4a390ULL,
            0xbd1829647d8b0cb5ULL, 0x3f970a3d70a3e876ULL, 0x3f7eb851eb854b99ULL,
            0x3f7eb851eb84c053ULL, 0x3f970a3d70a3ea15ULL, 0x3f7eb851eb854fbaULL,
            0x3f8eb851eb84eb4aULL, 0x3f970a3d70a3ec30ULL, 0x3f7eb851eb8550d1ULL,
            0xbd1848939ebae2e6ULL, 0x3f9eb851eb852cc4ULL, 0x3f7eb851eb855861ULL,
            0x3f7eb851eb84d046ULL, 0x3f9eb851eb8534ccULL, 0x3f7eb851eb854dbbULL,
            0x3f8eb851eb84e2abULL, 0x3f9eb851eb8532c9ULL, 0x3f7eb851eb8542b3ULL,
            0xbd15ef9b2bad9c8dULL, 0x3f970a3d70a3ecacULL, 0x3f8eb851eb852d25ULL,
            0x3f7eb851eb84b62dULL, 0x3f970a3d70a3eff0ULL, 0x3f8eb851eb8534b1ULL,
            0x3f8eb851eb84eb3fULL, 0x3f970a3d70a3f403ULL, 0x3f8eb851eb853a35ULL,
            0xbd1cfdf7e44170ffULL, 0x3f9eb851eb853164ULL, 0x3f8eb851eb852699ULL,
            0x3f7eb851eb84a658ULL, 0x3f9eb851eb8534b2ULL, 0x3f8eb851eb8537daULL,
            0x3f8eb851eb84e6dbULL, 0x3f9eb851eb85414aULL, 0x3f8eb851eb8536e7ULL,
            0xbd1b5c874b04bed9ULL, 0x3f970a3d70a3e91eULL, 0x3f970a3d70a3dd97ULL,
            0x3f7eb851eb84b39dULL, 0x3f970a3d70a3efa6ULL, 0x3f970a3d70a3e0e4ULL,
            0x3f8eb851eb84ee42ULL, 0x3f970a3d70a3f69dULL, 0x3f970a3d70a3e855ULL,
            0xbd213873d7868e6cULL, 0x3f9eb851eb852bcfULL, 0x3f970a3d70a3e887ULL,
            0x3f7eb851eb8493a7ULL, 0x3f9eb851eb8535b6ULL, 0x3f970a3d70a3e2d0ULL,
            0x3f8eb851eb84dbd2ULL, 0x3f9eb851eb854014ULL, 0x3f970a3d70a3e880ULL,
            0xbd20a3408ab16015ULL, 0x3f970a3d70a3e844ULL, 0x3f9eb851eb851fa4ULL,
            0x3f7eb851eb84a66eULL, 0x3f970a3d70a3eeb3ULL, 0x3f9eb851eb852c70ULL,
            0x3f8eb851eb84e211ULL, 0x3f970a3d70a3f573ULL, 0x3f9eb851eb852ce5ULL,
            0xbd19678ece1dd296ULL, 0x3f9eb851eb851baeULL, 0x3f9eb851eb851341ULL,
            0x3f7eb851eb8461aeULL, 0x3f9eb851eb85323aULL, 0x3f9eb851eb852724ULL,
            0x3f8eb851eb84dad7ULL, 0x3f9eb851eb85356aULL, 0x3f9eb851eb852e21ULL,
            0x3f970a3d70a3b89bULL, 0x3f970a3d70a3ee55ULL, 0x3cf97bc8f3efc980ULL,
            0x3f9eb851eb85018dULL, 0x3f970a3d70a3f5baULL, 0x3cf66e0c218c19e9ULL,
            0x3f970a3d70a3b4c1ULL, 0x3f9eb851eb8532f8ULL, 0x3ce059a704a24c5fULL,
            0x3f9eb851eb84f4ffULL, 0x3f9eb851eb853041ULL, 0x3d10684576d92c2cULL,
            0x3f970a3d70a3ba28ULL, 0x3f970a3d70a3f0b1ULL, 0x3f7eb851eb854344ULL,
            0x3f9eb851eb84fd65ULL, 0x3f970a3d70a3f56aULL, 0x3f7eb851eb854d25ULL,
            0x3f970a3d70a3b120ULL, 0x3f9eb851eb8536c4ULL, 0x3f7eb851eb853e53ULL,
            0x3f9eb851eb84f368ULL, 0x3f9eb851eb853eeeULL, 0x3f7eb851eb851da4ULL,
            0x3f970a3d70a3be14ULL, 0x3f970a3d70a3f5ceULL, 0x3f8eb851eb853a22ULL,
            0x3f9eb851eb85042fULL, 0x3f970a3d70a40128ULL, 0x3f8eb851eb852f0eULL,
            0x3f970a3d70a3b615ULL, 0x3f9eb851eb853d57ULL, 0x3f8eb851eb852d2eULL,
            0x3f9eb851eb84f93fULL, 0x3f9eb851eb854637ULL, 0x3f8eb851eb8528a8ULL,
            0x3f970a3d70a3c007ULL, 0x3f970a3d70a3fae1ULL, 0x3f970a3d70a3e5feULL,
            0x3f9eb851eb85096aULL, 0x3f970a3d70a40031ULL, 0x3f970a3d70a3e80dULL,
            0x3f970a3d70a3b80dULL, 0x3f9eb851eb85438aULL, 0x3f970a3d70a3e623ULL,
            0x3f9eb851eb84faebULL, 0x3f9eb851eb854a81ULL, 0x3f970a3d70a3e6f0ULL,
            0x3f970a3d70a3bca2ULL, 0x3f970a3d70a3fab3ULL, 0x3f9eb851eb85311cULL,
            0x3f9eb851eb8505faULL, 0x3f970a3d70a40264ULL, 0x3f9eb851eb8530f5ULL,
            0x3f970a3d70a3be6bULL, 0x3f9eb851eb853a7eULL, 0x3f9eb851eb8533caULL,
            0x3f9eb851eb84fde6ULL, 0x3f9eb851eb853f59ULL, 0x3f9eb851eb852b0cULL,
        }};
        return {displacement, 216, 0x4008000000000000ULL};
    }
    case pf::Kind::Prism1: {
        static constexpr std::array<std::uint64_t, 81> displacement{{
            0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
            0x3f8eb851eb852473ULL, 0xbcc615607cb2c3aaULL, 0xbcead25a5885003bULL,
            0x3f8eb851eb854708ULL, 0x3f8eb851eb851ed3ULL, 0xbd11fcd6a2765612ULL,
            0x3d18fce282f6f615ULL, 0x3f8eb851eb851015ULL, 0xbd09082d34c1091cULL,
            0x3cfbf42819ee667aULL, 0x3cc17e5583c46354ULL, 0x3f8eb851eb84ea31ULL,
            0x3f8eb851eb8531a7ULL, 0x3d1344ed791864a1ULL, 0x3f8eb851eb84fce6ULL,
            0x3f8eb851eb852520ULL, 0x3f8eb851eb85377fULL, 0x3f8eb851eb84eacfULL,
            0x3d09bf547d8bf385ULL, 0x3f8eb851eb853d87ULL, 0x3f8eb851eb84cf17ULL,
            0xbc93c6361b541a05ULL, 0xbcd05423a3afbd45ULL, 0x3f9eb851eb84f64aULL,
            0x3f8eb851eb84ff57ULL, 0x3d097fbfff7661ffULL, 0x3f9eb851eb85155dULL,
            0x3f8eb851eb84ffafULL, 0x3f8eb851eb855619ULL, 0x3f9eb851eb85120cULL,
            0xbd1437af7908025fULL, 0x3f8eb851eb853cb2ULL, 0x3f9eb851eb84fa3fULL,
            0x3f9eb851eb8532a4ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
            0x3f9eb851eb853e05ULL, 0x3f8eb851eb852e35ULL, 0xbd108cfabbf82bbcULL,
            0x3f9eb851eb851804ULL, 0xbcf50440b63e8354ULL, 0x3f8eb851eb852883ULL,
            0x3f9eb851eb85246bULL, 0x3f8eb851eb8525d1ULL, 0x3f8eb851eb8520c7ULL,
            0x3f9eb851eb8500e3ULL, 0x3d02bb2e901030b6ULL, 0x3f9eb851eb8528a3ULL,
            0x3f9eb851eb8504dfULL, 0x3f8eb851eb853cfcULL, 0x3f9eb851eb852352ULL,
            0x3f8eb851eb856708ULL, 0x3f9eb851eb852cbaULL, 0xbd03b694ad62d46cULL,
            0x3d1d11cf51dafc7bULL, 0x3f9eb851eb85344eULL, 0x0000000000000000ULL,
            0x3f8eb851eb853454ULL, 0x3f9eb851eb85298bULL, 0x3f8eb851eb84f9cbULL,
            0x3d1099b3dae1878aULL, 0x3f9eb851eb852874ULL, 0x3f8eb851eb84e0f6ULL,
            0x3f8eb851eb850b4aULL, 0x3f9eb851eb853977ULL, 0x3f9eb851eb84ff26ULL,
            0xbcf57dc386bea343ULL, 0x3f9eb851eb853dcfULL, 0x3f9eb851eb84eb01ULL,
            0x3f9eb851eb85469aULL, 0x3f9eb851eb853c17ULL, 0xbd0878c6785f926aULL,
            0x3f9eb851eb852ed5ULL, 0x3f9eb851eb853b8eULL, 0x3f8eb851eb852b47ULL,
            0x3f9eb851eb85048bULL, 0x3f9eb851eb851c00ULL, 0x3f9eb851eb851cdfULL,
        }};
        return {displacement, 1024, 0x4008000000000001ULL};
    }
    case pf::Kind::Prism2: {
        static constexpr std::array<std::uint64_t, 351> displacement{{
            0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
            0x3f8eb851eb85667cULL, 0xbd1f6c4a12e69170ULL, 0xbd0ae2ef32079102ULL,
            0x3f8eb851eb8573abULL, 0x3f8eb851eb851edeULL, 0x3d406af9a6b5a38eULL,
            0x3d41737bf2b8e818ULL, 0x3f8eb851eb853d94ULL, 0x3d333f06b9bc2083ULL,
            0x3d18bde1f5198376ULL, 0xbd3ac5e957e20eb9ULL, 0x3f8eb851eb84cdefULL,
            0x3f8eb851eb8550f3ULL, 0xbd47cb052df0a5b9ULL, 0x3f8eb851eb854ffbULL,
            0x3f8eb851eb85513eULL, 0x3f8eb851eb8425b4ULL, 0x3f8eb851eb85d64eULL,
            0x3d402548bef78e86ULL, 0x3f8eb851eb848ac6ULL, 0x3f8eb851eb84effaULL,
            0x3f7eb851eb8558e8ULL, 0xbcd6a81fc4c021f0ULL, 0x3d1b8f051c419e42ULL,
            0x3f8eb851eb85957bULL, 0x3f7eb851eb84e3a7ULL, 0x3d272c2f41b51028ULL,
            0x3f7eb851eb86b415ULL, 0x3f8eb851eb85629fULL, 0x3d3f0fef87935857ULL,
            0x3d3315ccfe778ed1ULL, 0x3f7eb851eb856534ULL, 0x3d1b5a357110bee9ULL,
            0x3f7eb851eb85a057ULL, 0xbd43764502170741ULL, 0x3f8eb851eb855b33ULL,
            0x3f8eb851eb8557ddULL, 0x3f7eb851eb828a01ULL, 0x3f8eb851eb856fb6ULL,
            0x3f7eb851eb8674b1ULL, 0x3f8eb851eb847728ULL, 0x3f8eb851eb8593b7ULL,
            0x3d323ec7d3b86ef8ULL, 0x3f7eb851eb8383a1ULL, 0x3f8eb851eb84c937ULL,
            0x3cef2074d91b2dcdULL, 0xbd250597c14a758fULL, 0x3f7eb851eb84bd48ULL,
            0x3f8eb851eb8555feULL, 0xbd3bb4ca6579b72bULL, 0x3f7eb851eb8513f5ULL,
            0x3f8eb851eb85528fULL, 0x3f8eb851eb849a3bULL, 0x3f7eb851eb86c634ULL,
            0x3d3aaf6acdd1e223ULL, 0x3f8eb851eb84e37fULL, 0x3f7eb851eb85a778ULL,
            0x3f7eb851eb861fb4ULL, 0x3f7eb851eb85325dULL, 0x3d2a22503fdb16fdULL,
            0x3f7eb851eb85fbb9ULL, 0x3f7eb851eb8324d8ULL, 0x3f8eb851eb854abfULL,
            0x3f7eb851eb8568b2ULL, 0xbd330ecade9fdc02ULL, 0x3f7eb851eb852bfdULL,
            0x3f8eb851eb856387ULL, 0x3f7eb851eb83bdbbULL, 0x3f7eb851eb85decfULL,
            0x3f7eb851eb866362ULL, 0x3f8eb851eb84d84fULL, 0x3f7eb851eb866f74ULL,
            0x3d315d678fe8bd6dULL, 0x3f7eb851eb847f04ULL, 0x3f7eb851eb8519f5ULL,
            0xbd3caead219be9efULL, 0xbd0a8114e9d6bc6dULL, 0x3f9eb851eb84f0ffULL,
            0x3f8eb851eb849e91ULL, 0xbd4372b7d93c908eULL, 0x3f9eb851eb8534acULL,
            0x3f8eb851eb8468c9ULL, 0x3f8eb851eb836bbdULL, 0x3f9eb851eb853f48ULL,
            0xbd35822b7884bbc8ULL, 0x3f8eb851eb83f2ceULL, 0x3f9eb851eb849a60ULL,
            0x3f7eb851eb83ef9cULL, 0xbd36d5a9975e57e9ULL, 0x3f9eb851eb85444eULL,
            0x3f8eb851eb847164ULL, 0x3f7eb851eb821d0eULL, 0x3f9eb851eb852d7dULL,
            0x3f7eb851eb83c8b0ULL, 0x3f8eb851eb83bc48ULL, 0x3f9eb851eb851769ULL,
            0xbd385080afb184fbULL, 0x3f7eb851eb83aeb2ULL, 0x3f9eb851eb84bf5cULL,
            0xbd1aea968832e953ULL, 0xbd2a5852b08f6debULL, 0x3f970a3d70a3a732ULL,
            0x3f8eb851eb8501c7ULL, 0xbd47481a3066f619ULL, 0x3f970a3d70a3f3e4ULL,
            0x3f8eb851eb84fa2aULL, 0x3f8eb851eb83dd12ULL, 0x3f970a3d70a4163bULL,
            0x3d17d986dcc44180ULL, 0x3f8eb851eb845b4cULL, 0x3f970a3d70a37f4eULL,
            0x3f7eb851eb83d879ULL, 0x3f7eb851eb8301c4ULL, 0x3f9eb851eb851445ULL,
            0x3f7eb851eb84cbbcULL, 0xbd3e8c33c3c510d5ULL, 0x3f970a3d70a3e9e5ULL,
            0x3f8eb851eb84f0aaULL, 0x3f7eb851eb826185ULL, 0x3f970a3d70a3f863ULL,
            0x3f7eb851eb852db7ULL, 0x3f8eb851eb84294bULL, 0x3f970a3d70a3e271ULL,
            0xbcf439557154f2f2ULL, 0x3f7eb851eb83d12cULL, 0x3f970a3d70a39169ULL,
            0x3f9eb851eb8554fcULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
            0x3f9eb851eb84da4bULL, 0x3f8eb851eb847b45ULL, 0x3d2dde2769c8c17aULL,
            0x3f9eb851eb8551d9ULL, 0xbd2f68a7098d7e1fULL, 0x3f8eb851eb855f12ULL,
            0x3f9eb851eb84f993ULL, 0x3f8eb851eb84094aULL, 0x3f8eb851eb8595a3ULL,
            0x3f970a3d70a40971ULL, 0xbd12db92f70d7f70ULL, 0xbce334d9bed36623ULL,
            0x3f9eb851eb8544d2ULL, 0x3f7eb851eb84b588ULL, 0x3d18a2b152011b78ULL,
            0x3f970a3d70a3cd65ULL, 0x3f8eb851eb84c95cULL, 0x3d372fb89416518cULL,
            0x3f970a3d70a406b1ULL, 0xbd3fcf18f5966d87ULL, 0x3f8eb851eb856074ULL,
            0x3f9eb851eb853277ULL, 0x3f7eb851eb83bfd6ULL, 0x3f8eb851eb856e8dULL,
            0x3f970a3d70a3d4c0ULL, 0x3f8eb851eb842511ULL, 0x3f8eb851eb85bbfeULL,
            0x3f9eb851eb855e87ULL, 0xbd1945ecf4caea28ULL, 0x3f7eb851eb8543d5ULL,
            0x3f9eb851eb84f5bdULL, 0x3f8eb851eb845c3cULL, 0x3f7eb851eb861664ULL,
            0x3f970a3d70a3f97eULL, 0x3f7eb851eb84b826ULL, 0x3d22fd52a4a6e150ULL,
            0x3f970a3d70a3ec62ULL, 0x3f7eb851eb83257fULL, 0x3f8eb851eb857b10ULL,
            0x3f970a3d70a408b2ULL, 0xbd3153e1e0b9b541ULL, 0x3f7eb851eb854346ULL,
            0x3f9eb851eb8534ccULL, 0x3f7eb851eb842bfeULL, 0x3f7eb851eb859ad6ULL,
            0x3f970a3d70a3d05fULL, 0x3f8eb851eb84734fULL, 0x3f7eb851eb867aaeULL,
            0x3f9eb851eb8524abULL, 0xbd3263702676b8e1ULL, 0x3f9eb851eb85ca78ULL,
            0x3f9eb851eb84cc27ULL, 0x3f8eb851eb830907ULL, 0x3f9eb851eb85b57eULL,
            0x3f970a3d70a3bf15ULL, 0xbd3cb966e0927b1dULL, 0x3f9eb851eb85897bULL,
            0x3f9eb851eb84ea6cULL, 0x3f7eb851eb82b476ULL, 0x3f9eb851eb85b9aeULL,
            0x3f970a3d70a37dcfULL, 0x3f8eb851eb834c15ULL, 0x3f9eb851eb858c9eULL,
            0x3f9eb851eb8528c8ULL, 0xbd390f2f27e5e484ULL, 0x3f970a3d70a45005ULL,
            0x3f9eb851eb84ed71ULL, 0x3f8eb851eb836c01ULL, 0x3f970a3d70a445d2ULL,
            0x3f970a3d70a39792ULL, 0x3f7eb851eb827cf2ULL, 0x3f9eb851eb85799aULL,
            0x3f970a3d70a3e0a5ULL, 0xbd40bd052fe2c14fULL, 0x3f970a3d70a4212eULL,
            0x3f9eb851eb850d4dULL, 0x3f7eb851eb83049aULL, 0x3f970a3d70a43ebfULL,
            0x3f970a3d70a3b335ULL, 0x3f8eb851eb83b442ULL, 0x3f970a3d70a43025ULL,
            0x3f8eb851eb8614baULL, 0x3f9eb851eb84f71eULL, 0x3d453f45743cb566ULL,
            0x3d4136d4ca81e755ULL, 0x3f9eb851eb84cd73ULL, 0x0000000000000000ULL,
            0x3f8eb851eb85b820ULL, 0x3f9eb851eb8510d2ULL, 0x3f8eb851eb8680cdULL,
            0x3d148ff5aa6ca3a9ULL, 0x3f9eb851eb84f1a4ULL, 0x3f8eb851eb84fdb6ULL,
            0x3f8eb851eb85c968ULL, 0x3f970a3d70a3d383ULL, 0x3d426134213a8dc0ULL,
            0x3f7eb851eb8778a0ULL, 0x3f9eb851eb8515c3ULL, 0x3d3d8bf364b0f3aaULL,
            0x3d44af4c4d96c9adULL, 0x3f970a3d70a3c2c3ULL, 0x3d25fbba5fe995d9ULL,
            0x3f8eb851eb85b3b6ULL, 0x3f970a3d70a3a4c1ULL, 0x3f8eb851eb860a42ULL,
            0x3f7eb851eb85d72eULL, 0x3f9eb851eb8521efULL, 0x3f8eb851eb85fe35ULL,
            0x3d374c2b315893e5ULL, 0x3f970a3d70a3aa0bULL, 0x3f8eb851eb84e963ULL,
            0x3f8eb851eb85d514ULL, 0x3f9eb851eb8507fdULL, 0x3f7eb851eb87e686ULL,
            0x3d30c2854c8e3aaeULL, 0x3f9eb851eb84ed9aULL, 0x3f7eb851eb852168ULL,
            0x3f7eb851eb87386cULL, 0x3f970a3d70a3d98fULL, 0x3d3a518df7b89c57ULL,
            0x3f7eb851eb865491ULL, 0x3f970a3d70a3b1bcULL, 0x3f8eb851eb85a7f6ULL,
            0x3f8eb851eb85a663ULL, 0x3f970a3d70a3b4bbULL, 0x3f7eb851eb874c5cULL,
            0x3f7eb851eb867b2dULL, 0x3f9eb851eb850af7ULL, 0x3f7eb851eb86aa65ULL,
            0x3d3b0ba549a5a1abULL, 0x3f970a3d70a3b504ULL, 0x3f7eb851eb856916ULL,
            0x3f8eb851eb851bedULL, 0x3f9eb851eb843ec8ULL, 0x3f9eb851eb864be3ULL,
            0xbd49fa3bdffdc850ULL, 0x3f9eb851eb840a9eULL, 0x3f9eb851eb8577cdULL,
            0x3f8eb851eb84f2b8ULL, 0x3f970a3d70a302a5ULL, 0x3f9eb851eb85b600ULL,
            0x3f7eb851eb82ef1fULL, 0x3f9eb851eb844020ULL, 0x3f9eb851eb860911ULL,
            0xbd409e4e67157f13ULL, 0x3f970a3d70a310a7ULL, 0x3f9eb851eb84fd11ULL,
            0x3f8eb851eb8575fcULL, 0x3f9eb851eb84b77aULL, 0x3f970a3d70a4ccf4ULL,
            0xbd350180154dcc23ULL, 0x3f9eb851eb848670ULL, 0x3f970a3d70a40e3eULL,
            0x3f7eb851eb83c468ULL, 0x3f970a3d70a30f1eULL, 0x3f9eb851eb857338ULL,
            0x3f8eb851eb855274ULL, 0x3f970a3d70a358e4ULL, 0x3f970a3d70a462a5ULL,
            0x3f7eb851eb84bae8ULL, 0x3f9eb851eb84a715ULL, 0x3f970a3d70a47db5ULL,
            0xbd1240c646e17c5aULL, 0x3f970a3d70a35b5dULL, 0x3f970a3d70a3bba5ULL,
            0x3f9eb851eb8556e4ULL, 0x3f9eb851eb845a8bULL, 0xbce8ab93260d8234ULL,
            0x3f9eb851eb85a1ccULL, 0x3f9eb851eb848e48ULL, 0x3f8eb851eb8569b5ULL,
            0x3f9eb851eb84fe6dULL, 0x3f970a3d70a35ac2ULL, 0x3d1e4136ffb96892ULL,
            0x3f970a3d70a42bceULL, 0x3f9eb851eb84b4b7ULL, 0x3d39c1bbd04207b8ULL,
            0x3f9eb851eb855786ULL, 0x3f970a3d70a34d33ULL, 0x3f8eb851eb855685ULL,
            0x3f970a3d70a44003ULL, 0x3f9eb851eb84d7f5ULL, 0x3f8eb851eb860427ULL,
            0x3f9eb851eb85770bULL, 0x3f9eb851eb849054ULL, 0x3f7eb851eb85aea6ULL,
            0x3f970a3d70a3f377ULL, 0x3f970a3d70a3928bULL, 0x3d376a86c5987aedULL,
            0x3f970a3d70a410efULL, 0x3f970a3d70a37874ULL, 0x3f8eb851eb85cc6fULL,
            0x3f9eb851eb853269ULL, 0x3f970a3d70a35929ULL, 0x3f7eb851eb85d1cbULL,
            0x3f970a3d70a437c7ULL, 0x3f9eb851eb84cb35ULL, 0x3f7eb851eb86d269ULL,
            0x3f9eb851eb85aaa9ULL, 0x3f9eb851eb83ab6eULL, 0x3f9eb851eb866b85ULL,
            0x3f9eb851eb85476cULL, 0x3f970a3d70a2a4e2ULL, 0x3f9eb851eb85f6b3ULL,
            0x3f970a3d70a42791ULL, 0x3f9eb851eb8407daULL, 0x3f9eb851eb865f47ULL,
            0x3f9eb851eb85a162ULL, 0x3f9eb851eb8421ccULL, 0x3f970a3d70a4a9b4ULL,
            0x3f970a3d70a3d983ULL, 0x3f970a3d70a2d5c9ULL, 0x3f9eb851eb85dfd1ULL,
            0x3f9eb851eb854b66ULL, 0x3f970a3d70a2f3c2ULL, 0x3f970a3d70a4633dULL,
            0x3f970a3d70a43472ULL, 0x3f9eb851eb846e28ULL, 0x3f970a3d70a4b953ULL,
        }};
        return {displacement, 1024, 0x4008000000000001ULL};
    }
    }
    throw std::runtime_error("unknown no-C baseline kind");
}
#if !(defined(__linux__) && defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__))
std::vector<std::uint64_t> read_pre_change_bits(const char* path, std::size_t expected_words) {
    const std::string context = "same-machine pre-change baseline '" + std::string(path) + "': ";
    const std::string guidance =
        "; set CHIPCAE_VEM_COPPER_PRECHANGE_BITS to a same-machine pre-change capture";
    std::ifstream in(path);
    require(in.is_open(), context + "cannot open file" + guidance);
    std::vector<std::uint64_t> words;
    for (std::string token; in >> token;) {
        std::uint64_t value = 0;
        const auto [end, error] =
            std::from_chars(token.data(), token.data() + token.size(), value, 10);
        require(error != std::errc::result_out_of_range,
                context + "overflow in decimal uint64 token '" + token + "'" + guidance);
        require(error == std::errc{} && end == token.data() + token.size(),
                context + "malformed decimal uint64 token '" + token + "'" + guidance);
        words.push_back(value);
        require(words.size() <= expected_words,
                context + "extra values; expected exactly " + std::to_string(expected_words) +
                    " words" + guidance);
    }
    require(!in.bad() && in.eof(), context + "file read error" + guidance);
    require(words.size() == expected_words,
            context + "missing values; expected exactly " + std::to_string(expected_words) +
                " words, got " + std::to_string(words.size()) + guidance);
    return words;
}
#endif
void pre_change_baseline(pf::Kind kind) {
#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__)
    std::cout << "no-C baseline source: hardcoded Linux baseline\n";
    const auto reference = captured_no_c_baseline(kind);
    std::vector<std::uint64_t> want{reference.displacement.size(), reference.temperature_count};
    want.insert(want.end(), reference.displacement.begin(), reference.displacement.end());
    want.insert(want.end(), reference.temperature_count, reference.temperature_bits);
#else
    const auto* path = std::getenv("CHIPCAE_VEM_COPPER_PRECHANGE_BITS");
    require(path && *path,
            "CHIPCAE_VEM_COPPER_PRECHANGE_BITS is unset or empty; set "
            "CHIPCAE_VEM_COPPER_PRECHANGE_BITS to a same-machine pre-change capture");
    std::cout << "no-C baseline source: same-machine file " << path << '\n';
    std::size_t offset = 0, count = 0, total = 0;
    for (auto current : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2}) {
        const auto reference = captured_no_c_baseline(current);
        const auto words = 2 + reference.displacement.size() + reference.temperature_count;
        if (current == kind) {
            offset = total;
            count = words;
        }
        total += words;
    }
    const auto stream = read_pre_change_bits(path, total);
    const auto segment = std::span<const std::uint64_t>(stream).subspan(offset, count);
    const std::vector<std::uint64_t> want(segment.begin(), segment.end());
#endif
    require(no_c_bits(kind) == want,
            "all no-C displacement/temperature bits and vector lengths match pre-change solver");
}
// Platform-specific baselines stay in the build directory. Capture before changing
// production, then check with exactly the same compiler/options/dependencies.
void baseline(const std::filesystem::path& path, bool write) {
    std::vector<std::uint64_t> got;
    for (auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2}) {
        auto values = no_c_bits(kind);
        got.insert(got.end(), values.begin(), values.end());
    }
    if (write) {
        require(!std::filesystem::exists(path), "never overwrite the pre-change baseline");
        std::ofstream out(path);
        for (auto value : got)
            out << value << '\n';
        require(out.good(), "write no-C baseline");
    } else {
        std::ifstream in(path);
        require(in.good(), "open pre-change no-C baseline");
        std::vector<std::uint64_t> want;
        std::uint64_t value;
        while (in >> value)
            want.push_back(value);
        require(in.eof(), "read complete no-C baseline");
        require(got == want, "every no-C displacement/temperature bit and vector length preserved");
    }
}
template <class F>
void timed(Suite& suite, const std::string& name, F&& body) {
    const auto start = std::chrono::steady_clock::now();
    suite.run(name, std::forward<F>(body));
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage");
    double rss = static_cast<double>(usage.ru_maxrss);
#ifdef __APPLE__
    rss /= 1024;
#endif
    std::cout << name << " wall_seconds="
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
              << " peak_rss_kib=" << rss << '\n';
}
void adapter_accepts_copper() {
    auto arrays = cube(1);
    arrays.copper_layer_of_layer = {0};
    arrays.copper_phi = {.5};
    const auto grid = take(fv::build_grid(arrays), "planar copper grid");
    const auto p = app::product::problem(inputs(arrays, true), arrays, nullptr, grid);
    require(p.cells.size() == 1, "planar metal copper produces a product cell");
}
// These cases catch dropped C/alpha3 tensors in the adapter, each kernel and
// product recovery, including the differing internal engineering shear orders.
using Tensor = std::array<double, 36>;
Tensor isotropic(double young, double poisson) {
    Tensor C{};
    const double mu = young / (2 * (1 + poisson));
    const double lambda = young * poisson / ((1 + poisson) * (1 - 2 * poisson));
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            C[6 * i + j] = lambda + (i == j ? 2 * mu : 0);
    for (std::size_t i = 3; i < 6; ++i)
        C[6 * i + i] = mu;
    return C;
}
template <class T>
void supply(T& material, const app::Constitutive& m) {
    material.C.emplace();
    for (std::size_t i = 0; i < 6; ++i)
        for (std::size_t j = 0; j < 6; ++j)
            (*material.C)[6 * i + j] = m.C(static_cast<int>(i), static_cast<int>(j));
    for (std::size_t i = 0; i < 3; ++i)
        material.alpha3[i] = m.alpha[static_cast<int>(i)];
}
void residual(const pf::Result& r) {
    require(r.zero_rhs || (r.reason > 0 && r.pc_used == "gamg"), "explicit GAMG converges");
    require(r.residual_norm <= kResidualDoor * r.rhs_norm, "multiplicative true residual");
}
void expansion(pf::Kind kind) {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "expansion grid");
    auto p = block(arrays, grid, kind);
    const auto m = app::mixture(base_material(), metal_material(), .5);
    require(std::abs(m.alpha[0] - m.alpha[2]) > kPatchDoor, "anisotropic thermal witness");
    for (auto& c : p.cells)
        supply(c.material, m);
    // Exactly six rigid-mode constraints from product::problem(), all compatible
    // with u_i=alpha_i*DeltaT*x_i; no exterior Dirichlet shell masks the load.
    const auto r =
        take(restart_regression_solve(grid, heat(grid), p), "anisotropic free expansion");
    residual(r);
    double error = 0;
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        for (std::size_t d = 0; d < 3; ++d)
            error = std::max(error,
                             std::abs(r.displacement[3 * n + d] -
                                      m.alpha[static_cast<int>(d)] * kRise * r.nodes[n][d]));
    near(error, 0, kPatchDoor, 0, "anisotropic point/face-mean displacement");
    if (kind == pf::Kind::Prism2) {
        const auto gradients = take(pf::internal::k2_projected_gradients(p, r), "Prism2 recovery");
        for (const auto& g : gradients)
            for (std::size_t d = 0; d < 3; ++d) {
                near(g.mean[d],
                     m.alpha[static_cast<int>(d)] * kRise * g.center[d],
                     kPatchDoor,
                     0,
                     "recovered cell mean thermal load");
                for (std::size_t a = 0; a < 3; ++a)
                    for (std::size_t q = 0; q < 4; ++q)
                        near(g.grad[d][a][q],
                             d == a && q == 0 ? m.alpha[static_cast<int>(d)] * kRise : 0,
                             kPatchDoor,
                             0,
                             "recovered affine thermal gradient");
            }
    }
}
void product_equivalence(pf::Kind kind, bool alternate_scalar = false) {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "isotropic equivalence grid");
    const auto p = block(arrays, grid, kind);
    auto supplied = p;
    for (auto& c : supplied.cells) {
        c.material.C = isotropic(c.material.young, c.material.poisson);
        c.material.alpha3.fill(c.material.alpha);
        if (alternate_scalar) {
            c.material.young = 7;
            c.material.poisson = .3;
            c.material.alpha = .004;
        }
    }
    const auto want = take(restart_regression_solve(grid, heat(grid), p), "scalar isotropic solve");
    const auto got =
        take(restart_regression_solve(grid, heat(grid), supplied), "tensor isotropic solve");
    residual(want);
    residual(got);
    relative(got.displacement, want.displacement, "isotropic C displacement equivalence");
}
namespace vk = chipcae::fem::detail;
vk::PrismCellInput prism1() {
    vk::PrismCellInput cell;
    cell.vertices = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    cell.z0 = 0;
    cell.z1 = 1;
    cell.material = {2, .2, .01};
    cell.eta = 1;
    cell.delta_temperature = kRise;
    return cell;
}
vk::PrismK2Input prism2() {
    vk::PrismK2Input cell;
    cell.vertices = prism1().vertices;
    cell.z0 = 0;
    cell.z1 = 1;
    cell.young = 2;
    cell.poisson = .2;
    return cell;
}
std::vector<double> flatten(const mfem::DenseMatrix& matrix) {
    std::vector<double> out;
    for (int i = 0; i < matrix.Height(); ++i)
        for (int j = 0; j < matrix.Width(); ++j)
            out.push_back(matrix(i, j));
    return out;
}
void kernel_equivalence() {
    const auto scalar1 = prism1();
    auto tensor1 = scalar1;
    tensor1.C = isotropic(2, .2);
    tensor1.alpha3.fill(.01);
    const auto a = take(vk::prism_element(scalar1), "scalar Prism1");
    const auto b = take(vk::prism_element(tensor1), "tensor Prism1");
    relative(flatten(b.stiffness), flatten(a.stiffness), "Prism1 stiffness equivalence");
    relative({b.thermal_load.GetData(), static_cast<std::size_t>(b.thermal_load.Size())},
             {a.thermal_load.GetData(), static_cast<std::size_t>(a.thermal_load.Size())},
             "Prism1 thermal load equivalence");
    const auto scalar2 = prism2();
    auto tensor2 = scalar2;
    tensor2.C = isotropic(2, .2);
    tensor2.alpha3.fill(.01);
    const auto c = take(vk::prism_element_k2(scalar2), "scalar Prism2");
    const auto d = take(vk::prism_element_k2(tensor2), "tensor Prism2");
    relative(d.stiffness.values, c.stiffness.values, "Prism2 full stiffness equivalence");
    relative(d.condensed_stiffness.values,
             c.condensed_stiffness.values,
             "Prism2 condensed stiffness equivalence");
}
void prism2_stability(bool laminate) {
    auto input = prism2();
    if (laminate) {
        supply(input, app::mixture(base_material(), metal_material(), .5));
    } else {
        // SPD orthotropic witness: kappa=4/3, mu=9, hence Eeq=108/13.
        input.C.emplace();
        const std::array<double, 6> diagonal{2, 3, 7, 11, 13, 17};
        for (std::size_t i = 0; i < diagonal.size(); ++i)
            (*input.C)[7 * i] = diagonal[i];
    }
    const auto e = take(vk::prism_element_k2(input), "anisotropic Prism2 stability");
    if (!laminate) {
        // The cube's xyz hourglass has zero face/cell means. Its P2 and
        // projected P1 gradients vanish by parity, isolating stabilization.
        std::vector<double> hourglass(e.dof_points.size());
        for (std::size_t a = 0; a < hourglass.size(); ++a) {
            const auto& x = e.dof_points[a];
            hourglass[a] = (x[0] - .5) * (x[1] - .5) * (x[2] - .5);
        }
        for (const auto* projection : {&e.displacement_projection,
                                       &e.gradient_projection[0],
                                       &e.gradient_projection[1],
                                       &e.gradient_projection[2]})
            for (std::size_t i = 0; i < projection->rows; ++i) {
                double value = 0;
                for (std::size_t a = 0; a < hourglass.size(); ++a)
                    value += (*projection)(i, a) * hourglass[a];
                near(value, 0, kRelativeDoor, 0, "hourglass lies in projector kernel");
            }
        const double norm2 =
            std::inner_product(hourglass.begin(), hourglass.end(), hourglass.begin(), 0.);
        require(norm2 > 0, "nonzero hourglass witness");
        for (std::size_t d = 0; d < 3; ++d) {
            double energy = 0;
            for (std::size_t a = 0; a < hourglass.size(); ++a)
                for (std::size_t b = 0; b < hourglass.size(); ++b)
                    energy += hourglass[a] * e.stiffness(3 * a + d, 3 * b + d) * hourglass[b];
            // Unit cube: volume=1, maximum extent h=1; analytic scale.
            near(energy, (108. / 13) * norm2, 0, kRelativeDoor, "Voigt-scaled kernel energy");
        }
    }
    for (const auto* matrix : {&e.stiffness, &e.condensed_stiffness}) {
        const double scale = maximum(matrix->values);
        require(std::isfinite(scale) && scale > 0, "finite nonzero anisotropic stiffness");
        for (std::size_t i = 0; i < matrix->rows; ++i)
            for (std::size_t j = 0; j < matrix->cols; ++j)
                near((*matrix)(i, j), (*matrix)(j, i), kRelativeDoor * scale, 0, "symmetry");
        // Affine means equal centroid values, so all six rigid motions can be
        // sampled at dof_points for both full and statically condensed matrices.
        for (std::size_t mode = 0; mode < 6; ++mode) {
            std::vector<double> rigid(matrix->rows);
            for (std::size_t a = 0; a < matrix->rows / 3; ++a) {
                const auto& x = e.dof_points[a];
                if (mode < 3) {
                    rigid[3 * a + mode] = 1;
                } else {
                    const auto d = mode - 3;
                    rigid[3 * a + (d + 1) % 3] = -x[(d + 2) % 3];
                    rigid[3 * a + (d + 2) % 3] = x[(d + 1) % 3];
                }
            }
            for (std::size_t i = 0; i < matrix->rows; ++i) {
                double force = 0;
                for (std::size_t j = 0; j < matrix->cols; ++j)
                    force += (*matrix)(i, j) * rigid[j];
                near(force, 0, kRelativeDoor * scale, 0, "six rigid modes remain null");
            }
        }
        // 3-2-1 pins at bottom vertices (0,0), (1,0), (1,1) remove precisely
        // the rigid motions. Independent Cholesky detects any other zero or
        // negative mode, including virtual modes hidden by affine patch tests.
        const std::array<std::size_t, 6> pins{0, 1, 2, 4, 5, 8};
        std::vector<std::size_t> free;
        for (std::size_t i = 0; i < matrix->rows; ++i)
            if (std::find(pins.begin(), pins.end(), i) == pins.end())
                free.push_back(i);
        vk::K2Matrix lower(free.size(), free.size());
        for (std::size_t i = 0; i < free.size(); ++i)
            for (std::size_t j = 0; j <= i; ++j) {
                double value = (*matrix)(free[i], free[j]);
                for (std::size_t k = 0; k < j; ++k)
                    value -= lower(i, k) * lower(j, k);
                if (i == j) {
                    require(std::isfinite(value) && value > kRelativeDoor * scale,
                            "anisotropic element is positive definite after rigid-mode pins");
                    lower(i, j) = std::sqrt(value);
                } else {
                    lower(i, j) = value / lower(j, j);
                }
            }
    }
}
void prism2_invalid_scale(const std::array<double, 36>& C) {
    auto input = prism2();
    input.C = C;
    const auto result = vk::prism_element_k2(input);
    rejected(result, "invalid supplied-C stabilization");
    require(result.error().path == "vem/k2/material",
            "invalid stabilization must fail through the material error path");
}
// Pure affine engineering shear gamma=1: u_component=x_derivative. Its
// integrated energy u^T K u is V*C_ss, without a factor of two. Unequal shear
// moduli expose the (xy,yz,xz) versus (yz,xz,xy) permutation.
void shear_energy(
    int order, std::size_t component, std::size_t derivative, int slot, bool anisotropic = true) {
    const auto mixture =
        app::mixture(base_material(), anisotropic ? metal_material() : base_material(), .5);
    double energy = 0, volume = 0;
    if (order == 1) {
        auto input = prism1();
        supply(input, mixture);
        const auto e = take(vk::prism_element(input), "anisotropic shear Prism1");
        std::vector<double> u(static_cast<std::size_t>(e.stiffness.Height()));
        for (std::size_t n = 0; n < 8; ++n) {
            const pf::Point x{input.vertices[n % 4][0], input.vertices[n % 4][1], n < 4 ? 0. : 1.};
            u[3 * n + component] = x[derivative];
        }
        for (std::size_t i = 0; i < u.size(); ++i)
            for (std::size_t j = 0; j < u.size(); ++j)
                energy += u[i] * e.stiffness(static_cast<int>(i), static_cast<int>(j)) * u[j];
        volume = e.volume;
    } else {
        auto input = prism2();
        supply(input, mixture);
        const auto e = take(vk::prism_element_k2(input), "anisotropic shear Prism2");
        std::vector<double> u(e.stiffness.rows);
        // For affine fields every normalized face/cell mean equals its centroid value.
        for (std::size_t n = 0; n < e.dof_points.size(); ++n)
            u[3 * n + component] = e.dof_points[n][derivative];
        for (std::size_t i = 0; i < u.size(); ++i)
            for (std::size_t j = 0; j < u.size(); ++j)
                energy += u[i] * e.stiffness(i, j) * u[j];
        volume = e.volume;
    }
    near(energy,
         volume * mixture.C(slot, slot),
         0,
         kRelativeDoor,
         "anisotropic engineering shear energy");
}
void hex_shear(std::size_t component, std::size_t derivative, int slot, bool anisotropic = true) {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "Hex27 shear grid");
    auto p = block(arrays, grid, pf::Kind::Hex27);
    const auto m =
        app::mixture(base_material(), anisotropic ? metal_material() : base_material(), .5);
    for (auto& c : p.cells) {
        supply(c.material, m);
        c.material.alpha3.fill(0);
        c.material.alpha = 0;
    }
    // u_c=x_d^2 is exactly representable by Q2; -div(C epsilon(u))_c=-2*C_ss.
    p.body = [=](const pf::Point&) {
        pf::Point f{};
        f[component] = -2 * m.C(slot, slot);
        return f;
    };
    p.essential = [=](const pf::Point& x, std::size_t d) -> std::optional<double> {
        if (x[0] == 0 || x[0] == 1 || x[1] == 0 || x[1] == 1 || x[2] == 0 || x[2] == 1)
            return d == component ? x[derivative] * x[derivative] : 0.;
        return std::nullopt;
    };
    const auto r =
        take(restart_regression_solve(grid, heat(grid), p), "Hex27 anisotropic shear solve");
    residual(r);
    double error = 0;
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        for (std::size_t d = 0; d < 3; ++d) {
            const double want =
                d == component ? r.nodes[n][derivative] * r.nodes[n][derivative] : 0;
            error = std::max(error, std::abs(r.displacement[3 * n + d] - want));
        }
    near(error, 0, kPatchDoor, 0, "Hex27 Q2 shear patch");
}
void coupled_energy(int order) {
    // A positive-definite tensor with distinct normal/shear cross-couplings.
    // C = C_iso + v*v^T, so the independent energy oracle is the isotropic
    // energy plus (v.epsilon)^2. This detects permutations on either index.
    auto C = isotropic(2, .2);
    const std::array<double, 6> v{.1, .2, .3, .4, .5, .6};
    const std::array<double, 6> strain{.2, -.1, .3, .4, -.5, .6};
    for (std::size_t i = 0; i < 6; ++i)
        for (std::size_t j = 0; j < 6; ++j)
            C[6 * i + j] += v[i] * v[j];
    const auto value = [&](const pf::Point& x, std::size_t d) {
        if (d == 0)
            return strain[0] * x[0] + strain[5] * x[1] + strain[4] * x[2];
        if (d == 1)
            return strain[1] * x[1] + strain[3] * x[2];
        return strain[2] * x[2];
    };
    double got = 0, vol = 0;
    if (order == 1) {
        auto in = prism1();
        in.C = C;
        const auto e = take(vk::prism_element(in), "coupled C Prism1");
        std::vector<double> u(24);
        for (std::size_t n = 0; n < 8; ++n) {
            const pf::Point x{in.vertices[n % 4][0], in.vertices[n % 4][1], n < 4 ? 0. : 1.};
            for (std::size_t d = 0; d < 3; ++d)
                u[3 * n + d] = value(x, d);
        }
        for (std::size_t i = 0; i < u.size(); ++i)
            for (std::size_t j = 0; j < u.size(); ++j)
                got += u[i] * e.stiffness(static_cast<int>(i), static_cast<int>(j)) * u[j];
        vol = e.volume;
    } else {
        auto in = prism2();
        in.C = C;
        const auto e = take(vk::prism_element_k2(in), "coupled C Prism2");
        std::vector<double> u(e.stiffness.rows);
        for (std::size_t n = 0; n < e.dof_points.size(); ++n)
            for (std::size_t d = 0; d < 3; ++d)
                u[3 * n + d] = value(e.dof_points[n], d);
        for (std::size_t i = 0; i < u.size(); ++i)
            for (std::size_t j = 0; j < u.size(); ++j)
                got += u[i] * e.stiffness(i, j) * u[j];
        vol = e.volume;
    }
    const double mu = 2 / (2 * (1 + .2)), lambda = 2 * .2 / ((1 + .2) * (1 - 2 * .2));
    const double trace = strain[0] + strain[1] + strain[2];
    double want = lambda * trace * trace, rank_one = 0;
    for (std::size_t i = 0; i < 6; ++i) {
        want += (i < 3 ? 2 * mu : mu) * strain[i] * strain[i];
        rank_one += v[i] * strain[i];
    }
    near(got,
         vol * (want + rank_one * rank_one),
         0,
         kRelativeDoor,
         "full C normal/shear coupling energy");
}
void hex_coupling() {
    const auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "Hex27 coupling grid");
    auto p = block(arrays, grid, pf::Kind::Hex27);
    const auto m = app::mixture(base_material(), metal_material(), .5);
    for (auto& c : p.cells) {
        supply(c.material, m);
        c.material.alpha3.fill(0);
        c.material.alpha = 0;
    }
    // u=(xy,0,0), epsilon_xx=y, gamma_xy=x. Thus
    // -div(C epsilon)_y = -(C12+C66), with other body components zero.
    p.body = [=](const pf::Point&) -> pf::Point { return {0, -(m.C(0, 1) + m.C(5, 5)), 0}; };
    p.essential = [](const pf::Point& x, std::size_t d) -> std::optional<double> {
        if (x[0] == 0 || x[0] == 1 || x[1] == 0 || x[1] == 1 || x[2] == 0 || x[2] == 1)
            return d == 0 ? x[0] * x[1] : 0.;
        return std::nullopt;
    };
    const auto r =
        take(restart_regression_solve(grid, heat(grid), p), "Hex27 normal coupling solve");
    residual(r);
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        for (std::size_t d = 0; d < 3; ++d)
            near(r.displacement[3 * n + d],
                 d == 0 ? r.nodes[n][0] * r.nodes[n][1] : 0,
                 kPatchDoor,
                 0,
                 "Hex27 mixed quadratic normal/shear patch");
}

mesh::cut::CutLayerArrays half_prisms(const mesh::HexMeshArrays& arrays) {
    mesh::cut::CutLayerArrays cut;
    auto& poly = cut.polyhedra.emplace();
    for (std::size_t e = 0; e < arrays.elem_gid.size(); ++e) {
        auto lo = vertex(arrays, e, 0), hi = vertex(arrays, e, 6);
        hi[0] = (lo[0] + hi[0]) / 2;
        for (const auto& ring : box_poly(lo, hi)) {
            for (auto point : ring) {
                poly.face_conn.push_back(static_cast<chipcae::Index>(poly.points.size() / 3));
                poly.points.insert(poly.points.end(), point.begin(), point.end());
            }
            poly.face_off.push_back(static_cast<chipcae::Index>(poly.face_conn.size()));
            poly.poly_faces.push_back(static_cast<chipcae::Index>(poly.face_off.size() - 2));
        }
        poly.poly_off.push_back(static_cast<chipcae::Index>(poly.poly_faces.size()));
        poly.parent_elem_gid.push_back(arrays.elem_gid[e]);
    }
    return cut;
}
struct LookupFixture {
    mesh::HexMeshArrays arrays = boxes({{0, 1, 2}, {0, 1}, {0, 1, 2, 3}}, true);
    fv::FvGrid grid;
    app::RunInputs in;
    LookupFixture() {
        // Two copper layers with reversed copper indexing and a non-copper spacer.
        arrays.copper_layer_of_layer = {1, -1, 0};
        arrays.copper_phi = {.125, .25, .75, .875};
        in = inputs(arrays, true);
        in.stack.layers[1].copper.reset();
        grid = take(fv::build_grid(arrays), "multi-layer lookup grid");
        // Permute only local element order, keeping the thermal CV order fixed.
        // A local-element/CV-based lookup now selects the wrong column.
        for (std::size_t e = 0; e < 3; ++e) {
            const auto other = 5 - e;
            std::swap(arrays.elem_gid[e], arrays.elem_gid[other]);
            std::swap(arrays.attribute[e], arrays.attribute[other]);
            for (std::size_t v = 0; v < 8; ++v)
                std::swap(arrays.hex[8 * e + v], arrays.hex[8 * other + v]);
        }
    }
};
void lookup_raw() {
    const LookupFixture f;
    for (const auto& item : std::array<std::array<double, 3>, 4>{
             {{0, 0, .75}, {0, 3, .875}, {2, 2, .125}, {2, 5, .25}}})
        near(app::product_copper_fraction(f.arrays,
                                          static_cast<std::size_t>(item[0]),
                                          static_cast<chipcae::Index>(item[1]),
                                          3,
                                          2),
             item[2],
             0,
             0,
             "exact copper-layer and parent-column lookup");
}
void lookup_missing() {
    const LookupFixture f;
    auto missing = f.arrays;
    missing.copper_phi.clear();
    near(app::product_copper_fraction(missing, 0, 3, 3, 2), 0, 0, 0, "missing map uses zero");
}
// Return C11 at a fixed parent so two opening references can be compared at the same f.
double check_lookup_adapter(LookupFixture& f,
                            pf::Kind kind,
                            const app::Material& inclusion,
                            bool vertical) {
    f.in.vem_order = kind == pf::Kind::Prism1 ? 1 : 2;
    const auto cut = half_prisms(f.arrays);
    const auto p =
        app::product::problem(f.in, f.arrays, kind == pf::Kind::Hex27 ? nullptr : &cut, f.grid);
    require(p.cells.size() == 6, "all copper and spacer parent cells retained");
    constexpr std::array<double, 6> fraction_by_gid{.75, 0, .125, .875, 0, .25};
    std::array<bool, 6> seen{};
    double c11 = 0;
    bool differs_from_planar = false;
    for (const auto& c : p.cells) {
        const auto gid = static_cast<std::size_t>(c.parent_elem_gid);
        require(gid < seen.size() && !seen[gid], "each parent GID appears exactly once");
        seen[gid] = true;
        require(c.kind == kind, "requested adapter cell order");
        require(f.grid.constituent_gid.at(static_cast<std::size_t>(
                    f.grid.constituent_off.at(c.source_cv))) == c.parent_elem_gid,
                "original thermal CV identity survives element permutation");
        if (gid % 3 == 1) {
            require(!c.material.C, "non-copper spacer keeps scalar material");
            continue;
        }
        const double fraction = f.arrays.copper_phi.empty() ? 0 : fraction_by_gid[gid];
        const auto planar = app::mixture(base_material(), inclusion, fraction);
        const auto want =
            vertical ? app::mixture_vertical(base_material(), inclusion, fraction) : planar;
        require(c.material.C.has_value(), "copper adapter supplies full C");
        if (gid == 5)
            c11 = (*c.material.C)[0];
        for (int i = 0; i < 6; ++i)
            for (int j = 0; j < 6; ++j) {
                const double got = (*c.material.C)[static_cast<std::size_t>(6 * i + j)];
                near(got, want.C(i, j), 0, kRelativeDoor, "row-major mixture C from parent GID");
                if (fraction > 0 && fraction < 1 &&
                    std::abs(got - planar.C(i, j)) > kRelativeDoor * std::abs(planar.C(i, j)))
                    differs_from_planar = true;
            }
        for (std::size_t d = 0; d < 3; ++d)
            near(c.material.alpha3[d],
                 want.alpha[static_cast<int>(d)],
                 0,
                 kRelativeDoor,
                 "mixture alpha3 from parent GID");
        near(c.eta, kind == pf::Kind::Hex27 ? 1 : .5, 0, kRelativeDoor, "geometry eta retained");
    }
    if (vertical)
        require(differs_from_planar, "vertical stiffness must differ from the planar laminate");
    return c11;
}
void lookup_adapter(pf::Kind kind, bool missing = false) {
    LookupFixture f;
    if (missing)
        f.arrays.copper_phi.clear();
    check_lookup_adapter(f, kind, metal_material(), false);
}
void lookup_vertical(pf::Kind kind) {
    LookupFixture f;
    for (auto& layer : f.in.stack.layers)
        if (layer.copper)
            layer.copper->orientation = "vertical";
    check_lookup_adapter(f, kind, metal_material(), true);
}
void lookup_opening(pf::Kind kind) {
    LookupFixture f;
    auto soft = base_material();
    soft.id = "soft-fill";
    soft.E = .25;
    soft.nu = .15;
    soft.alpha = .04;
    auto stiff = soft;
    stiff.id = "stiff-fill";
    stiff.E = 5;
    stiff.alpha = .005;
    f.in.materials.emplace(soft.id, soft);
    f.in.materials.emplace(stiff.id, stiff);
    auto with_fill = [&](const app::Material& fill) {
        for (auto& layer : f.in.stack.layers)
            if (layer.copper) {
                layer.copper->role = "opening";
                layer.copper->metal = fill.id;
            }
        return check_lookup_adapter(f, kind, fill, false);
    };
    const double soft_c11 = with_fill(soft);
    const double stiff_c11 = with_fill(stiff);
    require(std::abs(stiff_c11 - soft_c11) > kRelativeDoor * std::abs(soft_c11),
            "changing only the opening material reference changes stiffness");
}
template <class F>
void input_error(F&& operation, int code, const std::string& message) {
    try {
        operation();
    } catch (const app::InputError& error) {
        require(error.code == code,
                "error code for '" + message + "': " + std::to_string(error.code));
        require(error.what() == message,
                "exact diagnostic: expected '" + message + "', got '" + error.what() + "'");
        return;
    }
    require(false, "expected rejection: " + message);
}
void endpoint(pf::Kind kind, double fraction) {
    auto arrays = cube(2);
    const auto grid = take(fv::build_grid(arrays), "endpoint grid");
    // Product kernel equivalence uses conforming full cells. Adapter endpoint
    // construction is tested independently for both actual cut-prism orders.
    auto in = inputs(arrays, true);
    arrays.copper_layer_of_layer = {0};
    arrays.copper_phi.assign(4, fraction);
    auto p = app::product::problem(in, arrays, nullptr, grid);
    for (auto& c : p.cells)
        c.kind = kind;
    const auto got = take(restart_regression_solve(grid, heat(grid), p), "copper endpoint solve");
    auto plain_arrays = arrays;
    plain_arrays.copper_layer_of_layer = {-1};
    plain_arrays.copper_phi.clear();
    auto plain = block(plain_arrays, grid, kind);
    const auto material = fraction == 0 ? base_material() : metal_material();
    for (auto& c : plain.cells)
        c.material = {material.E, material.nu, material.alpha};
    const auto want =
        take(restart_regression_solve(grid, heat(grid), plain), "pure endpoint solve");
    residual(got);
    residual(want);
    relative(got.displacement, want.displacement, "copper endpoint displacement");
}

// Reuse cut_bilayer.cpp:329,337's 1% relative cross-discretization gate for
// maximum displacement and center warpage. Isotropic VEM stress-rate floors:
// vem_prism.cpp:52 (k=1), vem_k2.cpp:21-25 (k=2). For fixed SPD C, stress and
// energy norms have the same h order.
constexpr double kLaminateDoor = .01, kFirstOrderDoor = .8, kSecondOrderDoor = 1.5;
using Gradient = std::array<pf::Point, 3>;
using Strain = std::array<double, 6>;
Strain engineering(const Gradient& g) {
    return {g[0][0], g[1][1], g[2][2], g[1][2] + g[2][1], g[0][2] + g[2][0], g[0][1] + g[1][0]};
}
Strain hex_strain(const pf::Cell& c, const pf::Result& r, std::size_t cell, const pf::Point& x) {
    const pf::Point lo{c.footprint[0][0], c.footprint[0][1], c.z0};
    const pf::Point hi{c.footprint[2][0], c.footprint[2][1], c.z1};
    std::array<std::array<double, 3>, 3> value{}, derivative{};
    for (std::size_t a = 0; a < 3; ++a) {
        const double t = (x[a] - lo[a]) / (hi[a] - lo[a]);
        value[a] = {2 * (t - .5) * (t - 1), 4 * t * (1 - t), 2 * t * (t - .5)};
        derivative[a] = {(4 * t - 3) / (hi[a] - lo[a]),
                         (4 - 8 * t) / (hi[a] - lo[a]),
                         (4 * t - 1) / (hi[a] - lo[a])};
    }
    Gradient g{};
    for (std::size_t k = 0; k < 3; ++k)
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t i = 0; i < 3; ++i) {
                const std::array<std::size_t, 3> index{i, j, k};
                const auto node = r.cell_nodes[cell][i + 3 * j + 9 * k];
                for (std::size_t a = 0; a < 3; ++a) {
                    double weight = 1;
                    for (std::size_t b = 0; b < 3; ++b)
                        weight *= a == b ? derivative[b][index[b]] : value[b][index[b]];
                    for (std::size_t d = 0; d < 3; ++d)
                        g[d][a] += weight * r.displacement[3 * node + d];
                }
            }
    return engineering(g);
}
constexpr pf::Point kAmplitude{.2, -.3, .4};
double manufactured_value(const pf::Point& x, std::size_t d, const app::Constitutive& m) {
    return kAmplitude[d] *
               (x[0] * x[0] * x[0] + x[1] * x[1] * x[1] + x[2] * x[2] * x[2] + x[0] * x[1] * x[2]) +
           kRise * m.alpha[static_cast<int>(d)] * x[d];
}
Strain manufactured_strain(const pf::Point& x, const app::Constitutive& m) {
    Gradient g{};
    for (std::size_t d = 0; d < 3; ++d)
        for (std::size_t a = 0; a < 3; ++a)
            g[d][a] = kAmplitude[d] * (3 * x[a] * x[a] + x[(a + 1) % 3] * x[(a + 2) % 3]) +
                      (a == d ? kRise * m.alpha[static_cast<int>(d)] : 0);
    return engineering(g);
}
pf::Point manufactured_body(const pf::Point& x, const app::Constitutive& m) {
    // f_i = -sum_b d_b sigma_ib. Differentiate the analytic polynomial,
    // not the discrete stiffness or a sampled/interpolated exact solution.
    constexpr std::array<std::array<int, 3>, 3> slot{{{0, 5, 4}, {5, 1, 3}, {4, 3, 2}}};
    pf::Point body{};
    for (std::size_t b = 0; b < 3; ++b) {
        Gradient hessian{};
        for (std::size_t d = 0; d < 3; ++d)
            for (std::size_t a = 0; a < 3; ++a)
                hessian[d][a] = kAmplitude[d] * (a == b ? 6 * x[a] : x[3 - a - b]);
        const auto derivative = engineering(hessian);
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = 0; j < 6; ++j)
                body[i] -= m.C(slot[i][b], static_cast<int>(j)) * derivative[j];
    }
    return body;
}
double energy_error(const pf::Problem& p, const pf::Result& r, const app::Constitutive& m) {
    const auto kind = p.cells.front().kind;
    std::vector<pf::internal::K2ProjectedGradient> projected;
    if (kind == pf::Kind::Prism2)
        projected = take(pf::internal::k2_projected_gradients(p, r), "MMS k2 recovery");
    double error = 0, exact_energy = 0;
    // Independent tensor Gauss integration; degree 8 exceeds the degree 4
    // of the squared analytic strain error (including all mixed terms).
    const auto& rule = mfem::IntRules.Get(mfem::Geometry::CUBE, 8);
    for (std::size_t cell = 0; cell < p.cells.size(); ++cell) {
        const auto& c = p.cells[cell];
        Strain constant{};
        if (kind == pf::Kind::Prism1) {
            vk::PrismCellInput input{c.footprint,
                                     c.z0,
                                     c.z1,
                                     {c.material.young, c.material.poisson, c.material.alpha},
                                     c.eta,
                                     kRise,
                                     c.material.C,
                                     c.material.alpha3};
            const auto e = take(vk::prism_element(input), "MMS k1 strain projection");
            constexpr std::array<int, 6> order{0, 1, 2, 4, 5, 3};
            for (std::size_t a = 0; a < 6; ++a)
                for (std::size_t n = 0; n < r.cell_nodes[cell].size(); ++n)
                    for (std::size_t d = 0; d < 3; ++d)
                        constant[a] += e.strain_projection(order[a], static_cast<int>(3 * n + d)) *
                                       r.displacement[3 * r.cell_nodes[cell][n] + d];
        }
        const pf::Point lo{c.footprint[0][0], c.footprint[0][1], c.z0};
        const pf::Point length{c.footprint[2][0] - lo[0], c.footprint[2][1] - lo[1], c.z1 - lo[2]};
        for (int q = 0; q < rule.GetNPoints(); ++q) {
            const auto& ip = rule.IntPoint(q);
            const pf::Point x{
                lo[0] + length[0] * ip.x, lo[1] + length[1] * ip.y, lo[2] + length[2] * ip.z};
            Strain got = constant;
            if (kind == pf::Kind::Hex27)
                got = hex_strain(c, r, cell, x);
            if (kind == pf::Kind::Prism2) {
                const auto& projection = projected[cell];
                Gradient g{};
                for (std::size_t d = 0; d < 3; ++d)
                    for (std::size_t a = 0; a < 3; ++a) {
                        g[d][a] = projection.grad[d][a][0];
                        for (std::size_t b = 0; b < 3; ++b)
                            g[d][a] += projection.grad[d][a][b + 1] *
                                       (x[b] - projection.center[b]) / projection.scale;
                    }
                got = engineering(g);
            }
            const auto want = manufactured_strain(x, m);
            const double weight = ip.weight * length[0] * length[1] * length[2];
            for (std::size_t a = 0; a < 6; ++a)
                for (std::size_t b = 0; b < 6; ++b) {
                    const auto C = m.C(static_cast<int>(a), static_cast<int>(b));
                    error += weight * (got[a] - want[a]) * C * (got[b] - want[b]);
                    exact_energy += weight * want[a] * C * want[b];
                }
        }
    }
    require(std::isfinite(error) && error > 1e-28 && exact_energy > 0,
            "nonzero finite MMS energy norm");
    return std::sqrt(error / exact_energy);
}
void manufactured_convergence(pf::Kind kind) {
    const auto m = app::mixture(base_material(), metal_material(), .5);
    constexpr std::array<int, 3> refinements{2, 3, 4};
    std::array<double, 3> errors{};
    std::size_t level = 0;
    for (int n : refinements) {
        auto arrays = cube(n);
        arrays.copper_layer_of_layer = {0};
        arrays.copper_phi.assign(static_cast<std::size_t>(n * n), .5);
        const auto grid = take(fv::build_grid(arrays), "anisotropic MMS grid");
        auto p = app::product::problem(inputs(arrays, true), arrays, nullptr, grid);
        for (auto& c : p.cells)
            c.kind = kind;
        p.body = [m](const pf::Point& x) { return manufactured_body(x, m); };
        p.essential = [m](const pf::Point& x, std::size_t d) -> std::optional<double> {
            if (x[0] == 0 || x[0] == 1 || x[1] == 0 || x[1] == 1 || x[2] == 0 || x[2] == 1)
                return manufactured_value(x, d, m);
            return std::nullopt;
        };
        const auto r =
            take(restart_regression_solve(grid, heat(grid), p), "anisotropic manufactured solve");
        residual(r);
        require(r.free_dofs > 0, "MMS solves free interior DOFs");
        errors[level] = energy_error(p, r, m);
        std::cout << "MMS kind=" << static_cast<int>(kind) << " n=" << n
                  << " relative_energy_error=" << errors[level] << '\n';
        ++level;
    }
    const double floor = kind == pf::Kind::Prism1 ? kFirstOrderDoor : kSecondOrderDoor;
    for (std::size_t i = 1; i < errors.size(); ++i) {
        require(errors[i] < errors[i - 1], "MMS error strictly decreases at each refinement");
        const double rate = std::log(errors[i - 1] / errors[i]) /
                            std::log(static_cast<double>(refinements[i]) / refinements[i - 1]);
        std::cout << "MMS adjacent energy rate=" << rate << " floor=" << floor << '\n';
        require(std::isfinite(rate) && rate >= floor, "existing per-order energy-rate floor");
    }
    // Least-squares log(error) vs log(h), using all three refinement levels.
    double mean_h = 0, mean_error = 0;
    for (std::size_t i = 0; i < errors.size(); ++i) {
        mean_h += std::log(1.0 / refinements[i]) / 3;
        mean_error += std::log(errors[i]) / 3;
    }
    double covariance = 0, variance = 0;
    for (std::size_t i = 0; i < errors.size(); ++i) {
        const double log_h = std::log(1.0 / refinements[i]) - mean_h;
        covariance += log_h * (std::log(errors[i]) - mean_error);
        variance += log_h * log_h;
    }
    const double slope = covariance / variance;
    std::cout << "MMS least-squares energy slope=" << slope << " floor=" << floor << '\n';
    require(std::isfinite(slope) && slope >= floor, "three-level MMS least-squares energy slope");
}
struct LaminateObservables {
    double maximum_displacement{}, center_warpage{};
};
LaminateObservables laminate_observables(const pf::Result& r) {
    LaminateObservables out;
    double center = 0, corners = 0;
    std::size_t center_count = 0, corner_count = 0;
    for (std::size_t n = 0; n < r.nodes.size(); ++n) {
        pf::Point u{};
        for (std::size_t d = 0; d < 3; ++d)
            u[d] = r.displacement[3 * n + d];
        out.maximum_displacement = std::max(out.maximum_displacement, norm(u));
        const auto& x = r.nodes[n];
        if (x[2] != .3)
            continue;
        if (x[0] == .5 && x[1] == .5) {
            center = u[2];
            ++center_count;
        }
        if ((x[0] == 0 || x[0] == 1) && (x[1] == 0 || x[1] == 1)) {
            corners += u[2] / 4;
            ++corner_count;
        }
    }
    require(center_count == 1 && corner_count == 4, "unique top center and corner point DOFs");
    // The corner-plane value at the center is their average. Subtraction
    // removes the arbitrary rigid translation/tilt of the 3-2-1 constraints.
    out.center_warpage = center - corners;
    require(out.maximum_displacement > 0 && std::abs(out.center_warpage) > kPatchDoor,
            "nonzero laminate displacement and bending witness");
    return out;
}
void laminate_comparison(pf::Kind kind, double fraction) {
    constexpr int n = 8;
#ifdef CHIPCAE_RESTART_BOUNDARY_TEST
    // Same synthetic laminate construction, with thickness/width = 1/100.
    // Thin bending amplifies roundoff in the true residual; the diagnostic
    // assertions in paired() verify the premise instead of assuming it.
    const std::vector<double> z{0, 1. / 600, 2. / 600, 3. / 600, 4. / 600, 5. / 600, .01};
#else
    const std::vector<double> z{0, .05, .1, .15, .2, .25, .3};
#endif
    auto arrays = boxes({uniform(n), uniform(n), z}, true);
    // Two cells through each of three physical layers; only the top layer
    // contains copper, so uniform temperature produces a bending laminate.
    for (std::size_t i = 0; i < arrays.attr_table.entries.size(); ++i)
        arrays.attr_table.entries[i].layer = "L" + std::to_string(i / 2);
    arrays.copper_layer_of_layer = {-1, -1, 0};
    arrays.copper_phi.assign(n * n, fraction);
    auto in = inputs(arrays, true);
    in.stack.layers = {in.stack.layers[0], in.stack.layers[2], in.stack.layers[4]};
    in.stack.layers[0].copper.reset();
    in.stack.layers[1].copper.reset();
    const auto grid = take(fv::build_grid(arrays), "three-layer laminate grid");
    const auto fem = app::product::problem(in, arrays, nullptr, grid);
#ifdef CHIPCAE_RESTART_BOUNDARY_TEST
    // Use the real Hex27 reference, before the VEM column mutation.
    restart_boundary::paired(grid, heat(grid), fem);
    return;
#endif
    const auto q2 =
        take(restart_regression_solve(grid, heat(grid), fem), "laminate FEM Q2 reference");
    residual(q2);
    const auto want = laminate_observables(q2);
    auto vem = fem;
    std::size_t prism_count = 0, copper_prism_count = 0;
    for (auto& c : vem.cells)
        if (c.footprint[0][0] == 0 && c.footprint[0][1] == 0) {
            // The product discretization is Hex27 in regular cells and
            // VEM in boundary columns. Keep a conforming VEM column in
            // all three layers, including the copper layer.
            c.kind = kind;
            ++prism_count;
            if (c.material.C)
                ++copper_prism_count;
        }
    require(prism_count == 6 && copper_prism_count == 2,
            "hybrid laminate exercises VEM in each layer and copper cells");
    const auto r = take(restart_regression_solve(grid, heat(grid), vem), "laminate VEM solve");
    residual(r);
    const auto got = laminate_observables(r);
    std::cout << "laminate f=" << fraction << " kind=" << static_cast<int>(kind)
              << " maximum=" << got.maximum_displacement << " Q2=" << want.maximum_displacement
              << " center_warpage=" << got.center_warpage << " Q2=" << want.center_warpage << '\n';
    near(got.maximum_displacement,
         want.maximum_displacement,
         0,
         kLaminateDoor,
         "VEM/FEM Q2 maximum displacement");
    near(got.center_warpage, want.center_warpage, 0, kLaminateDoor, "VEM/FEM Q2 center warpage");
}

// Acceptance probes call the existing entry point; they do not select or parse
// its baseline for it. Restore the inherited environment even after an assertion.
constexpr const char* kPrechangeBits = "CHIPCAE_VEM_COPPER_PRECHANGE_BITS";
class PrechangeEnvironment {
public:
    explicit PrechangeEnvironment(const char* value) {
        if (const auto* inherited = std::getenv(kPrechangeBits))
            saved_ = inherited;
        require((value ? setenv(kPrechangeBits, value, 1) : unsetenv(kPrechangeBits)) == 0,
                "set up pre-change environment probe");
    }
    ~PrechangeEnvironment() {
        if (saved_)
            setenv(kPrechangeBits, saved_->c_str(), 1);
        else
            unsetenv(kPrechangeBits);
    }
    PrechangeEnvironment(const PrechangeEnvironment&) = delete;
    PrechangeEnvironment& operator=(const PrechangeEnvironment&) = delete;

private:
    std::optional<std::string> saved_;
};
class BaselineOutput {
public:
    BaselineOutput() : cout_(std::cout.rdbuf(text.rdbuf())), cerr_(std::cerr.rdbuf(text.rdbuf())) {}
    ~BaselineOutput() {
        std::cout.rdbuf(cout_);
        std::cerr.rdbuf(cerr_);
    }
    BaselineOutput(const BaselineOutput&) = delete;
    BaselineOutput& operator=(const BaselineOutput&) = delete;
    std::ostringstream text;

private:
    std::streambuf* cout_;
    std::streambuf* cerr_;
};
struct BaselineTrial {
    std::array<bool, 3> failed{};
    std::array<std::string, 3> output;
    bool adapter_passed = false;
    int exit_status = -1;
};
BaselineTrial probe_prechange_baselines(const char* value) {
    PrechangeEnvironment environment(value);
    BaselineOutput output;
    Suite probe;
    BaselineTrial result;
    std::size_t i = 0;
    for (auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2}) {
        const auto start = output.text.str().size();
        const auto failed_before = probe.failed;
        probe.run("pre-change no-C bitwise baseline " + std::to_string(static_cast<int>(kind)),
                  [&] { pre_change_baseline(kind); });
        result.failed[i] = probe.failed != failed_before;
        result.output[i++] = output.text.str().substr(start);
    }
    const auto passed_before = probe.passed;
    probe.run("planar copper adapter", adapter_accepts_copper);
    result.adapter_passed = probe.passed == passed_before + 1;
    result.exit_status = probe.finish();
    return result;
}
void require_baseline_outcomes(const BaselineTrial& trial, std::array<bool, 3> failures) {
    for (std::size_t i = 0; i < failures.size(); ++i)
        require(trial.failed[i] == failures[i],
                "baseline " + std::to_string(i) + (failures[i] ? " must fail: " : " must pass: ") +
                    trial.output[i]);
    require(trial.adapter_passed, "adapter still executes and passes after baseline cases");
    const bool any_failure =
        std::any_of(failures.begin(), failures.end(), [](bool x) { return x; });
    require(trial.exit_status == (any_failure ? 1 : 0), "Suite propagates baseline failure status");
}
class BaselineFixture {
public:
    BaselineFixture() {
        auto pattern =
            (std::filesystem::temp_directory_path() / "chipcae-vem-copper-XXXXXX").string();
        const auto* created = mkdtemp(pattern.data());
        require(created != nullptr, "create temporary baseline fixture directory");
        directory_ = created;
        path = directory_ / "pre-change.bits";
    }
    ~BaselineFixture() {
        std::error_code error;
        std::filesystem::remove_all(directory_, error);
    }
    BaselineFixture(const BaselineFixture&) = delete;
    BaselineFixture& operator=(const BaselineFixture&) = delete;
    void write(const std::vector<std::string>& words) const {
        std::ofstream out(path);
        for (const auto& word : words)
            out << word << '\n';
        out.close();
        require(out.good(), "write acceptance input fixture");
    }
    std::filesystem::path path;

private:
    std::filesystem::path directory_;
};
void prechange_source_acceptance(Suite& suite) {
#if defined(__linux__) && defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__)
    BaselineFixture absent;
    const auto missing = absent.path.string();
    for (const auto* value : {static_cast<const char*>(nullptr), "", missing.c_str()})
        suite.run("Linux hardcoded baseline ignores " +
                      std::string(value == nullptr ? "unset variable"
                                                   : (*value ? "missing file" : "empty variable")),
                  [&] {
                      const auto trial = probe_prechange_baselines(value);
                      require_baseline_outcomes(trial, {false, false, false});
                      for (const auto& log : trial.output)
                          require(log.find("hardcoded") != std::string::npos &&
                                      log.find("Linux") != std::string::npos,
                                  "each baseline must log its hardcoded Linux source: " + log);
                  });
#else
    const auto reject = [](const char* value, const std::string& problem = "") {
        constexpr const char* guidance =
            "set CHIPCAE_VEM_COPPER_PRECHANGE_BITS to a same-machine pre-change capture";
        const auto trial = probe_prechange_baselines(value);
        require_baseline_outcomes(trial, {true, true, true});
        for (const auto& log : trial.output) {
            require(log.find(guidance) != std::string::npos,
                    "each baseline must give same-machine capture guidance: " + log);
            if (value && *value)
                require(log.find(value) != std::string::npos,
                        "each baseline must identify the rejected path: " + log);
            if (!problem.empty())
                require(log.find(problem) != std::string::npos,
                        "each baseline must identify " + problem + ": " + log);
        }
        return trial;
    };
    suite.run("same-machine baseline rejects unset variable", [&] { reject(nullptr); });
    suite.run("same-machine baseline rejects empty variable", [&] { reject(""); });
    suite.run("same-machine baseline rejects nonexistent file", [&] {
        BaselineFixture fixture;
        reject(fixture.path.c_str());
    });
    suite.run("same-machine baseline rejects read error", [&] {
        BaselineFixture fixture;
        std::filesystem::create_directory(fixture.path);
        reject(fixture.path.c_str());
    });
    for (const std::size_t count : {0, 3076, 3078})
        suite.run("same-machine baseline rejects " + std::to_string(count) + " words", [&] {
            BaselineFixture fixture;
            fixture.write(std::vector<std::string>(count, "0"));
            reject(fixture.path.c_str(), "3077");
        });
    for (const auto* token : {"not-a-number", "18446744073709551616", "-1", "12x"})
        for (const std::size_t position : {0, 1705, 3076})
            suite.run("same-machine baseline rejects token " + std::string(token) + " at " +
                          std::to_string(position),
                      [&] {
                          BaselineFixture fixture;
                          std::vector<std::string> words(3077, "0");
                          words[position] = token;
                          fixture.write(words);
                          // All three cases must validate the entire stream, including
                          // an overflowing final token that also sets eofbit.
                          const auto trial = reject(fixture.path.c_str());
                          for (const auto& log : trial.output)
                              require(log.find(token) != std::string::npos ||
                                          log.find("token") != std::string::npos ||
                                          log.find("uint64") != std::string::npos ||
                                          log.find("decimal") != std::string::npos ||
                                          log.find("overflow") != std::string::npos,
                                      "malformed input needs an explicit parsing failure: " + log);
                      });

    // Value-mutation probes need an independent same-machine historical capture.
    // Missing/invalid captures are covered above and by the three original cases.
    // Never produce a valid expected fixture using no_c_bits or baseline(write).
    const auto* value = std::getenv(kPrechangeBits);
    const std::string inherited = value ? value : "";
    std::ifstream in(inherited);
    std::vector<std::string> captured;
    for (std::string word; in >> word;)
        captured.push_back(std::move(word));
    if (!in.eof() || captured.size() != 3077)
        return;
    suite.run("same-machine baseline accepts historical capture and logs source", [&] {
        const auto trial = probe_prechange_baselines(inherited.c_str());
        require_baseline_outcomes(trial, {false, false, false});
        for (const auto& log : trial.output)
            require(log.find("same-machine") != std::string::npos &&
                        log.find(inherited) != std::string::npos,
                    "each baseline must log its same-machine file source: " + log);
    });
    // Hand-checked layout: Hex27=593, Prism1=1107, Prism2=1377 words.
    // Fixed offsets expose a reader that trusts a corrupted length word.
    constexpr std::array<std::size_t, 3> offsets{0, 593, 1700};
    constexpr std::array<std::size_t, 3> lengths{593, 1107, 1377};
    for (std::size_t kind = 0; kind < offsets.size(); ++kind) {
        for (const auto word : std::array<std::size_t, 4>{0, 1, 5, lengths[kind] - 1})
            suite.run("same-machine zero-bit gate kind " + std::to_string(kind) + " word " +
                          std::to_string(word),
                      [&] {
                          auto changed = captured;
                          const auto index = offsets[kind] + word;
                          changed[index] = std::to_string(std::stoull(changed[index]) ^ 1ULL);
                          BaselineFixture fixture;
                          fixture.write(changed);
                          std::array<bool, 3> failures{};
                          failures[kind] = true;
                          require_baseline_outcomes(probe_prechange_baselines(fixture.path.c_str()),
                                                    failures);
                      });
        suite.run("same-machine displacement ordering kind " + std::to_string(kind), [&] {
            auto changed = captured;
            const auto first = offsets[kind] + 2;
            const auto other = offsets[kind] + 5;
            require(changed[first] != changed[other], "swap distinct captured displacement words");
            std::swap(changed[first], changed[other]);
            BaselineFixture fixture;
            fixture.write(changed);
            std::array<bool, 3> failures{};
            failures[kind] = true;
            require_baseline_outcomes(probe_prechange_baselines(fixture.path.c_str()), failures);
        });
    }
#endif
}

} // namespace
int main(int argc, char** argv) {
    PetscSession petsc(argc, argv);
    Suite suite;
#ifdef CHIPCAE_RESTART_BOUNDARY_TEST
    timed(suite, "copper real-system restart boundary", [&] {
        require(argc == 2 && std::string(argv[1]) == "restart_budget_exhausted", "boundary mode");
        laminate_comparison(pf::Kind::Prism1, .3);
    });
    return suite.finish();
#endif
    if (const auto* path = std::getenv("CHIPCAE_VEM_COPPER_BASELINE")) {
        const auto* requested_mode = std::getenv("CHIPCAE_VEM_COPPER_BASELINE_MODE");
        const std::string mode = requested_mode ? requested_mode : "check";
        timed(suite, mode, [&] {
            require(mode == "write" || mode == "check", "baseline mode");
            baseline(path, mode == "write");
        });
        return suite.finish();
    }
    for (auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2})
        timed(suite,
              "pre-change no-C bitwise baseline " + std::to_string(static_cast<int>(kind)),
              [&] { pre_change_baseline(kind); });
    timed(suite, "planar copper adapter", adapter_accepts_copper);
    for (auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2})
        timed(suite, "no-C bitwise repeat " + std::to_string(static_cast<int>(kind)), [&] {
            require(no_c_bits(kind) == no_c_bits(kind),
                    "no-C deterministic displacement/temperature");
        });
    timed(suite, "kernel isotropic full-C equivalence", kernel_equivalence);
    timed(
        suite, "Prism2 orthotropic stabilization and stability", [&] { prism2_stability(false); });
    timed(suite, "Prism2 copper laminate stability", [&] { prism2_stability(true); });
    for (const auto& [label, factor] : std::array<std::pair<const char*, double>, 6>{
             {{"zero", 0.},
              {"negative", -1.},
              {"overflow", 1e200},
              {"underflow", 1e-200},
              {"infinite", std::numeric_limits<double>::infinity()},
              {"NaN", std::numeric_limits<double>::quiet_NaN()}}})
        timed(suite, "Prism2 rejects invalid Voigt scale " + std::string(label), [&] {
            auto C = isotropic(2, .2);
            C[0] += 1; // SPD anisotropic tensor before scaling.
            for (auto& value : C)
                value *= factor;
            prism2_invalid_scale(C);
        });
    timed(suite, "Prism2 rejects zero Voigt denominator", [&] {
        std::array<double, 36> C{};
        for (std::size_t i = 0; i < 6; ++i)
            C[7 * i] = i < 3 ? 3 : -6; // kappa=1, mu=-3.
        prism2_invalid_scale(C);
    });
    timed(suite, "raw parent-column copper lookup", lookup_raw);
    timed(suite, "raw missing-map lookup", lookup_missing);
    for (auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2}) {
        const auto label = std::to_string(static_cast<int>(kind));
        timed(
            suite, "isotropic C product equivalence " + label, [&] { product_equivalence(kind); });
        timed(suite, "supplied C overrides scalar material " + label, [&] {
            product_equivalence(kind, true);
        });
        timed(suite, "anisotropic free expansion " + label, [&] { expansion(kind); });
        timed(suite, "adapter parent-column mixture " + label, [&] { lookup_adapter(kind); });
        timed(suite, "adapter missing copper map " + label, [&] { lookup_adapter(kind, true); });
        timed(
            suite, "vertical metal parent-column mixture " + label, [&] { lookup_vertical(kind); });
        timed(suite, "opening referenced fill mixture " + label, [&] { lookup_opening(kind); });
        for (double fraction : {0., 1.})
            timed(suite, "endpoint " + label + " f=" + std::to_string(fraction), [&] {
                endpoint(kind, fraction);
            });
    }
    struct Shear {
        std::size_t component, derivative;
        int slot;
        std::string name;
    };
    for (const auto& shear :
         std::array<Shear, 3>{{{1, 2, 3, "yz"}, {0, 2, 4, "xz"}, {0, 1, 5, "xy"}}}) {
        for (int order : {1, 2}) {
            timed(
                suite,
                "Prism" + std::to_string(order) + " scalar shear control " + shear.name,
                [&] { shear_energy(order, shear.component, shear.derivative, shear.slot, false); });
            timed(suite, "Prism" + std::to_string(order) + " shear energy " + shear.name, [&] {
                shear_energy(order, shear.component, shear.derivative, shear.slot);
            });
        }
        timed(suite, "Hex27 scalar shear control " + shear.name, [&] {
            hex_shear(shear.component, shear.derivative, shear.slot, false);
        });
        timed(suite, "Hex27 anisotropic shear " + shear.name, [&] {
            hex_shear(shear.component, shear.derivative, shear.slot);
        });
    }
    for (int order : {1, 2})
        timed(suite, "Prism" + std::to_string(order) + " coupled full-C energy", [&] {
            coupled_energy(order);
        });
    timed(suite, "Hex27 normal/shear coupling", hex_coupling);
    for (auto kind : {pf::Kind::Prism1, pf::Kind::Prism2})
        for (double fraction : {.3, .7})
            timed(suite,
                  "three-layer VEM/FEM Q2 laminate " + std::to_string(static_cast<int>(kind)) +
                      " f=" + std::to_string(fraction),
                  [&] { laminate_comparison(kind, fraction); });
    for (auto kind : {pf::Kind::Hex27, pf::Kind::Prism1, pf::Kind::Prism2})
        timed(suite, "anisotropic three-level MMS " + std::to_string(static_cast<int>(kind)), [&] {
            manufactured_convergence(kind);
        });
    // These errors are inherited from FEM pipeline.cpp:731-753. Each case is
    // independent so one early copper rejection cannot hide the other failures.
    using Mutation = std::function<void(LookupFixture&)>;
    struct Invalid {
        std::string name, diagnostic;
        Mutation mutate;
    };
    const std::vector<Invalid> invalids{
        {"fraction count",
         "invalid copper map dimensions",
         [](auto& f) { f.arrays.copper_phi.pop_back(); }},
        {"mapping count",
         "invalid copper map dimensions",
         [](auto& f) { f.arrays.copper_layer_of_layer.pop_back(); }},
        {"missing mapping",
         "invalid copper map dimensions",
         [](auto& f) { f.arrays.copper_layer_of_layer.clear(); }},
        {"actual stack count",
         "invalid copper map dimensions",
         [](auto& f) {
             auto layer = f.in.stack.layers.front();
             layer.name = "unused";
             f.in.stack.layers.push_back(layer);
         }},
        {"actual copper count",
         "invalid copper map dimensions",
         [](auto& f) { f.in.stack.layers[1].copper = f.in.stack.layers[0].copper; }},
        {"negative GID",
         "invalid element gid for copper map",
         [](auto& f) {
             f.grid.constituent_gid[0] = -1;
             f.arrays.elem_gid.back() = -1;
         }},
        {"GID column overflow",
         "invalid element gid for copper map",
         [](auto& f) {
             f.grid.constituent_gid[0] = 6;
             f.arrays.elem_gid.back() = 6;
         }},
        {"negative copper mapping",
         "invalid copper layer mapping",
         [](auto& f) { f.arrays.copper_layer_of_layer[0] = -1; }},
        {"copper mapping overflow",
         "invalid copper layer mapping",
         [](auto& f) { f.arrays.copper_layer_of_layer[0] = 2; }},
        {"spacer mapped as copper",
         "invalid copper layer mapping",
         [](auto& f) { f.arrays.copper_layer_of_layer[1] = 0; }},
        {"missing map still validates mapping",
         "invalid copper layer mapping",
         [](auto& f) {
             f.arrays.copper_phi.clear();
             f.arrays.copper_layer_of_layer[0] = -1;
         }},
    };
    for (const auto& invalid : invalids)
        timed(suite, invalid.name, [&] {
            LookupFixture f;
            invalid.mutate(f);
            input_error([&] { (void)app::product::problem(f.in, f.arrays, nullptr, f.grid); },
                        chipcae::ErrorCode::INPUT_INVALID,
                        invalid.diagnostic);
        });
    for (double fraction : {-0.0,
                            -.01,
                            1.01,
                            std::numeric_limits<double>::quiet_NaN(),
                            std::numeric_limits<double>::infinity(),
                            -std::numeric_limits<double>::infinity()})
        timed(suite, "invalid inactive fraction " + std::to_string(fraction), [&] {
            LookupFixture f;
            // Only GID 0 is active, but invalid data in layer L2, column 1
            // must be found by the complete-array validation, as on FEM.
            f.grid.cv_volume = {1};
            f.grid.constituent_off = {0, 1};
            f.grid.constituent_gid = {0};
            f.arrays.copper_phi[1] = fraction;
            input_error([&] { (void)app::product::problem(f.in, f.arrays, nullptr, f.grid); },
                        chipcae::ErrorCode::INPUT_INVALID,
                        "invalid copper fraction");
        });
    struct InvalidEntry {
        std::string role, orientation, field, value;
    };
    for (const auto& entry :
         std::array<InvalidEntry, 3>{{{"via", "planar", "role", "via"},
                                      {"metal", "diagonal", "orientation", "diagonal"},
                                      {"opening", "vertical", "opening", "vertical"}}})
        timed(suite, "invalid copper " + entry.role + "/" + entry.orientation, [&] {
            LookupFixture f;
            // The permuted first parent belongs to L2.
            auto& copper = *f.in.stack.layers[2].copper;
            copper.role = entry.role;
            copper.orientation = entry.orientation;
            try {
                (void)app::product::problem(f.in, f.arrays, nullptr, f.grid);
            } catch (const app::InputError& error) {
                const std::string message = error.what();
                require(error.code == chipcae::ErrorCode::INPUT_INVALID && error.code == 14,
                        "expected INPUT_INVALID (14): " + message);
                for (const auto& token : {std::string("L2"), entry.field, entry.value}) {
                    // "vertical" inside the old hyphenated task name is not a diagnostic.
                    const auto pos = message.find(token);
                    require(pos != std::string::npos && (pos == 0 || message[pos - 1] != '-'),
                            "missing " + token + " in diagnostic: " + message);
                }
                return;
            }
            require(false, "invalid copper entry accepted");
        });
    timed(suite, "missing opening fill", [&] {
        LookupFixture f;
        auto& copper = *f.in.stack.layers[2].copper;
        copper.role = "opening";
        copper.metal = "unmapped-fill";
        input_error([&] { (void)app::product::problem(f.in, f.arrays, nullptr, f.grid); },
                    chipcae::ErrorCode::MATERIAL_MAPPING_MISSING,
                    "material mapping missing: unmapped-fill");
    });
    timed(suite, "missing layer keeps original error", [&] {
        LookupFixture f;
        f.in.stack.layers[2].name = "absent";
        input_error([&] { (void)app::product::problem(f.in, f.arrays, nullptr, f.grid); },
                    chipcae::ErrorCode::CUT_UNSUPPORTED,
                    "vem/material: isotropic layer material required");
    });
    for (const auto& pair :
         std::array<std::pair<chipcae::Index, std::size_t>, 2>{{{-1, 3}, {6, 3}}})
        timed(suite, "lookup invalid GID " + std::to_string(pair.first), [&] {
            LookupFixture f;
            input_error(
                [&] {
                    (void)app::product_copper_fraction(f.arrays, 0, pair.first, pair.second, 2);
                },
                chipcae::ErrorCode::INPUT_INVALID,
                "invalid element gid for copper map");
        });
    for (const auto& dimensions : std::array<std::array<std::size_t, 2>, 2>{{{0, 2}, {3, 0}}})
        timed(suite,
              "lookup zero dimensions nz=" + std::to_string(dimensions[0]) +
                  " columns=" + std::to_string(dimensions[1]),
              [&] {
                  LookupFixture f;
                  input_error(
                      [&] {
                          (void)app::product_copper_fraction(
                              f.arrays, 0, 0, dimensions[0], dimensions[1]);
                      },
                      chipcae::ErrorCode::INPUT_INVALID,
                      "invalid copper map dimensions");
              });
    timed(suite, "lookup validates mapping before missing-map zero", [&] {
        LookupFixture f;
        f.arrays.copper_phi.clear();
        f.arrays.copper_layer_of_layer[0] = -2;
        input_error([&] { (void)app::product_copper_fraction(f.arrays, 0, 0, 3, 2); },
                    chipcae::ErrorCode::INPUT_INVALID,
                    "invalid copper layer mapping");
    });
    prechange_source_acceptance(suite);
    return suite.finish();
}
