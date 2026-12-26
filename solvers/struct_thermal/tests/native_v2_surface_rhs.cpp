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
    if (f.native.explicit6)
        for (const auto& face : f.native.boundaries)
            if (face.kind != "adiabatic") {
                b.reference = face.temperature_K;
                break;
            }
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
int main() try {
    Kokkos::ScopeGuard guard;
    for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free}) {
        auto [f, p] = fixture(false, 2, 16, 0);
        auto volume = solution(f, p, op);
        p.sources.clear();
        f.native.volumes.clear();
        // Synthetic 30 W: 历史硬编码，非签认值。
        f.native.surfaces.push_back({"S", "D", {{0, 0, 0}, {1, 1, 0}, 30}, 4});
        validate_native_sources(f);
        BoundarySet b{};
        b.reference = f.boundary[0];
        if (f.native.explicit6)
            for (const auto& face : f.native.boundaries)
                if (face.kind != "adiabatic") {
                    b.reference = face.temperature_K;
                    break;
                }
        b.face[5] = {2, 298.15, 1000};
        std::ostringstream ledger;
        auto loads = surface_loads(f, b.surface_watts, ledger);
        b.surface_load = &loads;
        Options o;
        o.op = op;
        auto result = solve_native(p, o, b);
        require(bool(result), "surface solve failed");
        const auto& r = result.value();
        close(r.balance.input_W, 30);
        close(r.balance.injected_W, 30);
        close(r.balance.external_W, 30);
        for (std::size_t i = 0; i < r.rise.size(); ++i) {
            double z = (double(i) + .5) / 16;
            close(r.reference_K + r.rise[i], 298.15 + 30.0 / 1000 + 30.0 / 2 * (1 - z));
        }
        // Equal total power does not imply equal physics: bottom face flux gives
        // a linear profile, distributed volume heating gives a quadratic profile.
        require(r.rise[0] > volume.rise[0] + 1, "lost physical distinction");
        require(ledger.str().find("injected_W=30") != std::string::npos, "missing ledger");
    }
    auto [f, p] = fixture(false, 2, 1, 0);
    f.size = {2, 2, 1};
    f.axis[0] = {0, .25, 1};
    f.axis[1] = {0, .5, 1};
    f.dies.at("D").hi = {2, 2, 1};
    f.native.volumes.clear();
    f.native.surfaces.push_back({"partial", "D", {{.125, .25, 0}, {.75, 1, 0}, 30}, 4});
    validate_native_sources(f);
    double watts = 0;
    std::ostringstream ledger;
    auto loads = surface_loads(f, watts, ledger);
    close(loads[0], 2);
    close(loads[1], 4);
    close(loads[2], 8);
    close(loads[3], 16);
    auto original = f.native.surfaces[0];
    for (int bad = 0; bad < 5; ++bad) {
        f.native.surfaces[0] = original;
        auto& s = f.native.surfaces[0];
        if (bad == 0)
            s.region.lo[2] = s.region.hi[2] = .1;
        if (bad == 1)
            s.region.hi[0] = s.region.lo[0];
        if (bad == 2)
            s.region.watts = -1;
        if (bad == 3)
            s.region.watts = std::numeric_limits<double>::infinity();
        if (bad == 4)
            s.target_die_id = "missing";
        bool rejected = false;
        try {
            validate_native_sources(f);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "invalid surface accepted");
    }
    bool rejected = false;
    try {
        Reader in(std::string("invalid_face"));
        (void)native_face(in);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    require(rejected, "invalid face accepted");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
