#define main struct_thermal_product_main
#include "../src/product.cpp"
#undef main

// All fixtures are synthetic. 298.15、1000、30：历史硬编码，非签认值。
namespace {
std::pair<Frame, Problem> fixture(bool legacy, int normal, int n, int kind) {
    std::ostringstream text;
    text << "chipcae.native-input/2 ";
    for (int d = 0; d < 3; ++d)
        text << (d == normal ? n : 1) << ' ';
    for (int d = 0; d < 3; ++d)
        for (int i = 0; i <= (d == normal ? n : 1); ++i)
            text << std::setprecision(17) << double(i) / (d == normal ? n : 1) << ' ';
    text << "scalar 1 2 2 2 ";
    for (int i = 0; i < n; ++i)
        text << "0 ";
    text << "0 ";
    for (int i = 0; i < n; ++i)
        text << "0 ";
    if (legacy)
        text << "legacy 301 298.15 1000 ";
    else {
        text << "explicit6 ";
        for (int side = 0; side < 6; ++side) {
            text << native_faces[std::size_t(side)] << ' ';
            if (side == 2 * normal + 1)
                text << "convective 298.15 1000 ";
            else if (kind == 1 && side == 2 * normal)
                text << "fixed 301 ";
            else
                text << "adiabatic ";
        }
    }
    text << "1 V D 0 0 0 1 1 1 30 0 1 D 0 0 0 ";
    for (int d = 0; d < 3; ++d)
        text << (d == normal ? n : 1) << ' ';
    text << '0';
    Reader in(text.str());
    auto f = grid(in, default_max_cells);
    auto p = problem(in, f, default_max_cells);
    // Poison unused legacy physical values: explicit6 must use only declared faces
    // and its independent numerical reference.
    if (!legacy) {
        p.bottom_K = -123;
        p.ambient_K = -456;
        p.h = -1;
    }
    return {std::move(f), std::move(p)};
}
Result solution(const Frame& f, const Problem& p, Operator op) {
    Options o;
    o.op = op;
    BoundarySet b{};
    b.reference = f.boundary[0];
    for (int s = 0; s < 6; ++s) {
        const auto& v = f.native.boundaries[std::size_t(s)];
        b.face[s] = {v.kind == "adiabatic" ? 0 : (v.kind == "fixed" ? 1 : 2), v.temperature_K, v.h};
    }
    auto r = f.native.explicit6 ? solve_native(p, o, b) : solve(p, o);
    if (!r)
        throw std::runtime_error(r.error().path + ": " + r.error().reason);
    return std::move(r.value());
}
void close(double a, double b) {
    require(std::abs(a - b) <= 1e-10 + 1e-12 * std::max(std::abs(a), std::abs(b)),
            "numeric mismatch");
}
} // namespace
int main(int argc, char** argv) try {
    if (argc > 1 && std::string_view(argv[1]) == "PENDING") {
        std::cerr << "PENDING: real RB1 source ID UNKNOWN in stable ID inventory; signed identity "
                     "required\n";
        return 1;
    }
    if (argc > 1 && std::string_view(argv[1]) == "entry") {
        auto [f, p] = fixture(false, 2, 16, 0);
        run(f, p, "explicit6-entry.field", Options{});
        close(f.temperature[0],
              298.15 + 30.0 / 1000 + 30.0 / 4 * (1 - .5 / 16 * (.5 / 16)) + 30.0 / 4096);
        std::filesystem::remove("explicit6-entry.field");
        return 0;
    }
    const std::string prefix = "chipcae.native-input/2 1 1 1 0 1 0 1 0 1 scalar 1 1 1 1 0 0 0 ";
    const std::string faces = "explicit6 xmin adiabatic xmax adiabatic ymin adiabatic ymax "
                              "adiabatic zmin adiabatic zmax convective 300 2 ";
    const std::string suffix = "0 0 1 D 0 0 0 1 1 1 0";
    for (const auto& boundary :
         {std::string("explicit6 xmin fixed 300 "),
          faces + "zmax fixed 300 ",
          std::string("explicit6 xmax fixed 300 xmin adiabatic ymin adiabatic ymax adiabatic zmin "
                      "adiabatic zmax adiabatic "),
          std::string("explicit6 xmin fixed 0 xmax adiabatic ymin adiabatic ymax adiabatic zmin "
                      "adiabatic zmax adiabatic "),
          std::string("explicit6 xmin convective 300 -1 xmax adiabatic ymin adiabatic ymax "
                      "adiabatic zmin adiabatic zmax adiabatic "),
          std::string("explicit6 xmin adiabatic xmax adiabatic ymin adiabatic ymax adiabatic zmin "
                      "adiabatic zmax adiabatic "),
          faces + "legacy 300 300 2 ",
          std::string("legacy 300 300 2 ") + faces,
          std::string("explicit6 -x fixed 300 xmax adiabatic ymin adiabatic ymax adiabatic zmin "
                      "adiabatic zmax adiabatic ")}) {
        bool rejected = false;
        try {
            Reader in(prefix + boundary + suffix);
            auto f = grid(in, default_max_cells);
            (void)problem(in, f, default_max_cells);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "accepted invalid boundary");
    }
    Kokkos::ScopeGuard guard;
    for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free}) {
        for (int normal = 0; normal < 3; ++normal) {
            auto [f, p] = fixture(false, normal, 16, 0);
            auto r = solution(f, p, op);
            for (std::size_t i = 0; i < r.rise.size(); ++i) {
                double z = (double(i) + .5) / 16;
                // Cell-centred FV quadratic: exact continuum value plus q*dz^2/(8*k).
                double expected =
                    298.15 + 30.0 / 1000 + 30.0 / 4 * (1 - z * z) + 30.0 / (16 * 16 * 16);
                close(r.reference_K + r.rise[i], expected);
            }
            auto mirrored = f;
            std::swap(mirrored.native.boundaries[2 * std::size_t(normal)],
                      mirrored.native.boundaries[2 * std::size_t(normal) + 1]);
            auto reverse = solution(mirrored, p, op);
            for (std::size_t i = 0; i < r.rise.size(); ++i)
                close(reverse.rise[i], r.rise[r.rise.size() - 1 - i]);
            for (int side = 0; side < 6; ++side)
                close(reverse.balance.side_W[std::size_t(side)], side == 2 * normal ? 30 : 0);
            close(r.balance.external_W, 30);
            for (int side = 0; side < 6; ++side)
                close(r.balance.side_W[std::size_t(side)], side == 2 * normal + 1 ? 30 : 0);
        }
        // Verify second-order convergence to the continuum slab solution.
        double previous = 0;
        for (int n : {8, 16, 32}) {
            auto [cf, cp] = fixture(false, 2, n, 0);
            auto cr = solution(cf, cp, op);
            double z = .5 / n;
            double exact = 298.15 + 30.0 / 1000 + 30.0 / 4 * (1 - z * z);
            double error = cr.reference_K + cr.rise[0] - exact;
            close(error, 30.0 / (16 * n * n));
            if (previous > 0)
                close(previous / error, 4);
            previous = error;
        }
        auto [f, p] = fixture(false, 2, 16, 1);
        auto [lf, lp] = fixture(true, 2, 16, 1);
        auto a = solution(f, p, op), b = solution(lf, lp, op);
        for (std::size_t i = 0; i < a.rise.size(); ++i)
            close(a.rise[i] + a.reference_K, b.rise[i] + b.reference_K);
        close(a.balance.external_W, b.balance.external_W);
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
