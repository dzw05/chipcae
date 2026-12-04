#include "chipcae/mesh/background/tensor_grid.hpp"
#include "chipcae/mesh/cut/detail/outline_nonconvex.hpp"
#include "chipcae/mesh/cut/region_cut.hpp"
#include "concave_test_util.hpp"
#include "fvm_test_util.hpp"

#include <cctype>
#include <filesystem>
#include <fstream>

using namespace fvm_test;
namespace cut = mesh::cut;

namespace {
struct Sample {
    mesh::HexMeshArrays mesh;
    cut::CutLayerArrays cut;
};

mesh::Layer solid_layer(const std::string& name) {
    mesh::Layer l;
    l.name = name;
    l.kind = "Explicit";
    l.material = "solid";
    l.body = name;
    l.thickness = .001;
    l.n_elem_min = 1;
    return l;
}
mesh::Footprint footprint(const std::vector<std::array<double, 2>>& ring) {
    mesh::Footprint f;
    f.box = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    f.polygon = ring;
    for (const auto& p : ring)
        for (int d = 0; d < 2; ++d) {
            f.box[d] = std::min(f.box[d], p[d]);
            f.box[d + 2] = std::max(f.box[d + 2], p[d]);
        }
    return f;
}
mesh::StackModel model(bool sandwich = false, bool full = false) {
    mesh::StackModel s;
    s.id = "fvm_partial_shared_face";
    s.unit = "m";
    s.outline.box = {0, 0, .02, .02};
    auto lid = solid_layer("lid");
    lid.material.clear();
    lid.body.clear();
    // Keep the bounding box equal to the outline: a rectangular lid would
    // insert its edges into the tensor axes and accidentally remove all cuts.
    const std::vector<std::array<double, 2>> ring =
        full ? std::vector<std::array<double, 2>>{{0, 0}, {.02, 0}, {.02, .02}, {0, .02}}
             : std::vector<std::array<double, 2>>{
                   {0, 0}, {.02, 0}, {.02, .0113}, {.0113, .02}, {0, .02}};
    lid.regions = {{"lid_region", "solid", "lid", footprint(ring)}};
    s.layers = {solid_layer("base"), lid};
    if (sandwich)
        s.layers.push_back(solid_layer("cover"));
    return s;
}
Sample pipeline(mesh::StackModel s) {
    mesh::GridOptions o;
    o.nx = o.ny = 8;
    o.levels = 1;
    o.max_ratio = 10;
    auto m = take(mesh::build_tensor_grid(s, o), "build_tensor_grid");
    const auto geometry = take(cut::region_cut_planes(s, m), "region_cut_planes");
    auto result = take(cut::detail::apply_outline_cut_general(m, s.outline, {}, geometry),
                       "apply_outline_cut_general");
    return {std::move(m), result ? std::move(*result) : cut::CutLayerArrays{}};
}
Sample synthetic() {
    auto s = pipeline(model());
    require(!s.cut.psf_area.empty(), "production pipeline must export partial shared faces");
    return s;
}
std::size_t element(const Sample& s, std::int64_t gid) {
    const auto it = std::find(s.mesh.elem_gid.begin(), s.mesh.elem_gid.end(), gid);
    require(it != s.mesh.elem_gid.end(), "test record GID must exist");
    return static_cast<std::size_t>(it - s.mesh.elem_gid.begin());
}
std::size_t cv(const fv::FvGrid& g, std::int64_t gid) {
    const auto it = std::find(g.cv_elem_gid.begin(), g.cv_elem_gid.end(), gid);
    require(it != g.cv_elem_gid.end(), "record must retain its CV");
    return static_cast<std::size_t>(it - g.cv_elem_gid.begin());
}
struct FullFace {
    double area;
    Vec center, h, vector;
};
FullFace full_face(const Sample& s, std::size_t r) {
    const auto e = element(s, s.cut.psf_elem_gid[1].at(r));
    const auto lo = vertex(s.mesh, e, 0), hi = vertex(s.mesh, e, 6);
    const auto h = sub(hi, lo);
    const int side = s.cut.psf_side.at(r) ^ 1, axis = side / 2;
    const double area = h[(axis + 1) % 3] * h[(axis + 2) % 3];
    auto center = mul(add(lo, hi), .5);
    center[axis] = side % 2 ? hi[axis] : lo[axis];
    Vec vector{};
    vector[axis] = (side % 2 ? 1 : -1) * area;
    return {area, center, h, vector};
}
// The oracle is the divergence identity V*I; neither defect uses the other
// implementation as its expected tensor. Reverting to absolute subtraction
// must lose the representation improvement on the small fixture cells.
long double absolute_coordinate_defect(const fv::FvGrid& g, std::size_t c) {
    long double moment[3][3]{};
    for (auto j = g.cv_face_off[c]; j < g.cv_face_off[c + 1]; ++j) {
        const auto& f = g.faces[g.cv_faces[j]];
        const auto sign = f.lo == static_cast<std::int64_t>(c) ? 1 : -1;
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b)
                moment[a][b] += sign * static_cast<long double>(f.area_vector[a]) *
                                (static_cast<long double>(f.centroid[b]) - g.cv_centroid[c][b]);
    }
    long double defect = 0;
    const long double volume = g.cv_volume[c];
    for (int a = 0; a < 3; ++a)
        for (int b = 0; b < 3; ++b)
            defect = std::max(defect, std::abs(moment[a][b] - (a == b ? volume : 0)) / volume);
    return defect;
}
void geometry(const fv::FvGrid& g) {
    require(!g.cv_volume.empty(), "nonempty physical grid");
    for (std::size_t c = 0; c < g.cv_volume.size(); ++c) {
        const auto defect = take(fv::detail::geometry_defect(g, c), "geometry_defect");
        near(defect, 0, 1e-12, 0, "every CV geometry defect <= 1e-12");
        std::ostringstream comparison;
        comparison << std::setprecision(17)
                   << "local offset defect <= absolute coordinate defect + 1e-15 gid="
                   << g.cv_elem_gid[c] << " new=" << defect
                   << " old=" << absolute_coordinate_defect(g, c);
        require(defect <= absolute_coordinate_defect(g, c) + 1e-15L, comparison.str());
    }
    near(g.max_identity_defect, 0, 1e-12, 0, "max_identity_defect <= 1e-12");
}
// Catch loss of authoritative record values, opposite-side errors, or a remainder
// attached to the cut CV. The oracle uses parent extents and signed first moments.
std::vector<std::size_t> split_faces(const Sample& s, const fv::FvGrid& g) {
    require(!s.cut.psf_area.empty(), "split checks require records");
    std::set<std::size_t> internal_ids, remainder_ids;
    for (std::size_t r = 0; r < s.cut.psf_area.size(); ++r) {
        const auto cut_cv = cv(g, s.cut.psf_elem_gid[0][r]);
        const auto uncut_cv = cv(g, s.cut.psf_elem_gid[1][r]);
        const auto uncut_parent = element(s, s.cut.psf_elem_gid[1][r]);
        const auto full = full_face(s, r);
        const int side = s.cut.psf_side[r], axis = side / 2;
        const double rem_area = full.area - s.cut.psf_area[r];
        std::vector<std::size_t> shared, remainder;
        for (std::size_t i = 0; i < g.faces.size(); ++i) {
            const auto& f = g.faces[i];
            if (f.hi >= 0 && ((f.lo == static_cast<std::int64_t>(cut_cv) &&
                               f.hi == static_cast<std::int64_t>(uncut_cv)) ||
                              (f.hi == static_cast<std::int64_t>(cut_cv) &&
                               f.lo == static_cast<std::int64_t>(uncut_cv))))
                shared.push_back(i);
            if (f.lo == static_cast<std::int64_t>(uncut_cv) && f.hi == -1 && f.axis == -1 &&
                f.side == 6 && f.parent_elem == static_cast<std::int64_t>(uncut_parent) &&
                f.area_vector[axis] * full.vector[axis] > 0)
                remainder.push_back(i);
        }
        require(shared.size() == 1, "each psf record has exactly one internal face");
        require(remainder.size() == 1, "each psf record has exactly one uncut embedded remainder");
        require(internal_ids.insert(shared[0]).second, "internal face consumed once");
        require(remainder_ids.insert(remainder[0]).second, "remainder face consumed once");
        const auto& f = g.faces[shared[0]];
        const auto& rem = g.faces[remainder[0]];
        require(f.axis == axis && f.side == -1 && f.lo < f.hi, "internal face axis and ordering");
        require(f.area == s.cut.psf_area[r], "internal area == authoritative psf_area");
        require(rem.area == rem_area, "remaining area == A_full - psf_area");
        const auto outward =
            mul(f.area_vector, f.lo == static_cast<std::int64_t>(uncut_cv) ? 1 : -1);
        for (int d = 0; d < 3; ++d) {
            require(f.centroid[d] == s.cut.psf_centroid[r][d],
                    "internal centroid == authoritative psf_centroid");
            near(outward[d] + rem.area_vector[d],
                 full.vector[d],
                 1e-12 * full.area,
                 0,
                 "split outward area vectors sum to full face");
            near(rem.area_vector[d],
                 d == axis ? (side % 2 ? -rem_area : rem_area) : 0,
                 1e-12 * full.area,
                 0,
                 "remainder vector follows uncut outward normal");
            const auto expected =
                (static_cast<long double>(full.area) * full.center[d] -
                 static_cast<long double>(s.cut.psf_area[r]) * s.cut.psf_centroid[r][d]) /
                rem_area;
            near(rem.centroid[d],
                 static_cast<double>(expected),
                 1e-12 * full.h[d],
                 0,
                 "remainder centroid from signed first-moment formula");
        }
    }
    // Uncut parents had no embedded faces before splitting: detect extra leftovers.
    for (std::size_t i = 0; i < g.faces.size(); ++i) {
        const auto& f = g.faces[i];
        if (f.side == 6 && g.cv_kind.at(static_cast<std::size_t>(f.lo)) == 0)
            require(remainder_ids.contains(i), "no extra embedded faces on uncut CVs");
    }
    geometry(g);
    return {remainder_ids.begin(), remainder_ids.end()};
}
void append_record(cut::CutLayerArrays& c,
                   std::int64_t cut_gid,
                   std::int64_t uncut_gid,
                   int side,
                   double area,
                   Vec center) {
    c.psf_elem_gid[0].push_back(cut_gid);
    c.psf_elem_gid[1].push_back(uncut_gid);
    c.psf_side.push_back(side);
    c.psf_area.push_back(area);
    c.psf_centroid.push_back(center);
}
void erase_record(cut::CutLayerArrays& c) {
    for (auto& gids : c.psf_elem_gid)
        gids.erase(gids.begin());
    c.psf_side.erase(c.psf_side.begin());
    c.psf_area.erase(c.psf_area.begin());
    c.psf_centroid.erase(c.psf_centroid.begin());
}
void clear_records(cut::CutLayerArrays& c) {
    c.psf_elem_gid = {};
    c.psf_side.clear();
    c.psf_area.clear();
    c.psf_centroid.clear();
}
void psf_rejected(const Sample& s) {
    const auto result = fv::build_grid(s.mesh, &s.cut);
    rejected(result, "invalid psf record", "psf mismatch");
    require(result.error().reason.find("gid=") != std::string::npos &&
                result.error().reason.find("side=") != std::string::npos,
            "psf mismatch must identify GID and side: " + result.error().reason);
}
// Independent exact sub-box quadrature from the shared test helper, with two
// Cartesian parents. Covers every side, either GID traversal order and rank data.
Sample axial(int axis, bool cut_high, bool missing_opening = false) {
    TestAxes axes{{0, 1}, {0, 1}, {0, 1}};
    if (axis == 0)
        axes.x = {0, 1, 2};
    else if (axis == 1)
        axes.y = {0, 1, 2};
    else
        axes.z = {0, 1, 2};
    Sample s{boxes(std::move(axes)), {}};
    const std::size_t e = cut_high ? 1 : 0, other = 1 - e;
    auto lo = vertex(s.mesh, e, 0), hi = vertex(s.mesh, e, 6);
    hi[(axis + 1) % 3] = .625;
    if (missing_opening)
        hi[axis] = lo[axis] + .5;
    append_sub_box(s.cut, s.mesh, e, lo, hi);
    s.mesh.partitioning[e] = 1;
    s.mesh.partitioning[other] = 0;
    auto center = mul(add(vertex(s.mesh, other, 0), vertex(s.mesh, other, 6)), .5);
    center[axis] = 1;
    center[(axis + 1) % 3] = .3125;
    append_record(s.cut,
                  s.mesh.elem_gid[e],
                  s.mesh.elem_gid[other],
                  2 * axis + (cut_high ? 0 : 1),
                  .625,
                  center);
    return s;
}
void full_control() {
    auto s = pipeline(model(false, true));
    require(s.cut.psf_elem_gid[0].empty() && s.cut.psf_elem_gid[1].empty() &&
                s.cut.psf_side.empty() && s.cut.psf_area.empty() && s.cut.psf_centroid.empty(),
            "full coverage exports no psf records");
    clear_records(s.cut);
    const auto g = take(fv::build_grid(s.mesh, &s.cut), "full-face control");
    const auto nx = s.mesh.axes[0].size() - 1, ny = s.mesh.axes[1].size() - 1,
               nz = s.mesh.axes[2].size() - 1;
    require(g.cv_volume.size() == nx * ny * nz, "full control retains all parents");
    require(g.faces.size() == (nx + 1) * ny * nz + nx * (ny + 1) * nz + nx * ny * (nz + 1),
            "full control face count equals full Cartesian pairing");
    for (const auto& f : g.faces) {
        require(f.axis >= 0 && f.axis < 3, "full control has only Cartesian faces");
        const auto e = static_cast<std::size_t>(f.parent_elem);
        const auto lo = vertex(s.mesh, e, 0), hi = vertex(s.mesh, e, 6), h = sub(hi, lo);
        const int axis = f.axis;
        require(f.area == h[(axis + 1) % 3] * h[(axis + 2) % 3], "full face exact area");
        for (int d = 0; d < 3; ++d) {
            const auto expected =
                d == axis ? (f.area_vector[d] > 0 ? hi[d] : lo[d]) : lo[d] + h[d] / 2;
            require(f.centroid[d] == expected, "full face exact analytic centroid");
        }
    }
    geometry(g);
}
fv::ThermalProblem source_problem(const fv::FvGrid& g) {
    auto p = problem(g, {1, 1, 1});
    p.rtol = 1e-12;
    require(g.cv_volume.size() + g.faces.size() <= 20000, "acceptance DOF <= 20000");
    std::fill(p.q_vol.begin(), p.q_vol.end(), 1000);
    p.bcs = {dirichlet("face:zmin", 0)};
    return p;
}
void uniform_temperature() {
    const auto s = synthetic();
    const auto g = take(fv::build_grid(s.mesh, &s.cut), "uniform-field build_grid");
    split_faces(s, g);
    auto p = source_problem(g);
    std::fill(p.q_vol.begin(), p.q_vol.end(), 0);
    p.bcs.clear();
    std::set<std::string> targets;
    for (const auto& f : g.faces)
        if (f.hi < 0 && f.side != 6)
            targets.insert(target(f));
    require(!targets.empty(), "uniform case has external Dirichlet faces");
    constexpr double T0 = 300;
    for (const auto& name : targets)
        p.bcs.push_back(dirichlet(name, T0));
    const auto result = solve(g, s.mesh, p);
    for (const auto* field : {&result.T_cell, &result.T_face})
        for (auto temperature : *field)
            near(temperature, T0, 1e-12 * T0, 0, "uniform cell/face temperature relative <= 1e-12");
}
void energy_balance() {
    const auto s = synthetic();
    const auto g = take(fv::build_grid(s.mesh, &s.cut), "energy build_grid");
    split_faces(s, g);
    auto p = source_problem(g);
    const auto result = solve(g, s.mesh, p);
    long double Q = 0, boundary = 0;
    for (std::size_t c = 0; c < g.cv_volume.size(); ++c)
        Q += static_cast<long double>(p.q_vol[c]) * g.cv_volume[c];
    for (std::size_t i = 0; i < g.faces.size(); ++i)
        if (g.faces[i].hi < 0)
            boundary += result.face_flux[i];
    require(Q > 0, "independently integrated source Q > 0");
    near(static_cast<double>((boundary - Q) / Q),
         0,
         1e-9,
         0,
         "outward boundary heat flux balances volume source to 1e-9");
}
void embedded_robin(bool positive_h) {
    const auto s = synthetic();
    const auto g = take(fv::build_grid(s.mesh, &s.cut), "Robin build_grid");
    const auto remainders = split_faces(s, g);
    auto p = source_problem(g);
    fv::ThermalBc robin{};
    robin.kind = fv::ThermalBc::Kind::Robin;
    robin.target = "boundary:embedded";
    robin.h = positive_h ? 7 : 0;
    robin.T_inf = .25;
    p.bcs.push_back(robin);
    const auto result = solve(g, s.mesh, p);
    if (!positive_h) {
        p.bcs.pop_back();
        const auto adiabatic = solve(g, s.mesh, p);
        for (const auto& fields : {std::pair{&result.T_cell, &adiabatic.T_cell},
                                   std::pair{&result.T_face, &adiabatic.T_face},
                                   std::pair{&result.face_flux, &adiabatic.face_flux}})
            for (std::size_t i = 0; i < fields.first->size(); ++i)
                near(fields.first->at(i),
                     fields.second->at(i),
                     0,
                     1e-12,
                     "explicit h=0 matches default adiabatic");
    }
    double scale = 0;
    for (auto flux : result.face_flux)
        scale = std::max(scale, std::abs(flux));
    require(scale > 0, "Robin test has nonzero heat flow");
    for (auto i : remainders) {
        const auto expected = robin.h * g.faces[i].area * (result.T_face[i] - robin.T_inf);
        near(result.face_flux[i],
             expected,
             1e-9 * scale,
             1e-9,
             "remainder integrated Robin flux h*A*(T_face-T_inf)");
    }
}

// Fixture input reader follows test_mesh_shared_face_opening's production path.
// Only outline and mesh_box are read; expected.json and decomposition are unused.
struct Array {
    std::vector<Array> items;
    std::string atom;
};
Array read_array(std::istream& in) {
    in >> std::ws;
    Array a;
    if (in.peek() == '[') {
        in.get();
        in >> std::ws;
        while (in.peek() != ']') {
            a.items.push_back(read_array(in));
            in >> std::ws;
            if (in.peek() == ',')
                in.get();
            else
                require(in.peek() == ']', "fixture array separator");
            in >> std::ws;
        }
        in.get();
    } else if (in.peek() == '"') {
        in.get();
        std::getline(in, a.atom, '"');
    } else {
        while (in && in.peek() != ',' && in.peek() != ']' && !std::isspace(in.peek()))
            a.atom += static_cast<char>(in.get());
        require(!a.atom.empty(), "fixture scalar");
    }
    require(bool(in), "complete fixture array");
    return a;
}
Array field(const std::string& text, const std::string& name) {
    const auto key = text.find('"' + name + '"');
    require(key != std::string::npos, "fixture field " + name);
    const auto colon = text.find(':', key);
    require(colon != std::string::npos, "fixture field colon");
    std::istringstream in(text.substr(colon + 1));
    return read_array(in);
}
void fixture(const std::string& name) {
    std::ifstream in(std::filesystem::path(CHIPCAE_PSF_FIXTURE_ROOT) / name / "input.json");
    require(bool(in), "open fixture input " + name);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    auto s = model();
    std::vector<std::array<double, 2>> ring;
    for (const auto& p : field(text, "outline").items) {
        require(p.items.size() == 2, "fixture outline xy dimension");
        ring.push_back({std::stod(p.items[0].atom), std::stod(p.items[1].atom)});
    }
    const auto box = field(text, "mesh_box");
    require(box.items.size() == 2 && box.items[0].items.size() == 3 &&
                box.items[1].items.size() == 3,
            "fixture mesh_box dimension");
    s.layers.back().thickness =
        std::stod(box.items[1].items[2].atom) - std::stod(box.items[0].items[2].atom);
    require(s.layers.back().thickness > 0, "fixture positive thickness");
    s.layers.back().regions.front().footprint = footprint(ring);
    const auto sample = pipeline(std::move(s));
    require(!sample.cut.psf_area.empty(), "fixture exports partial shared faces");
    const auto g = take(fv::build_grid(sample.mesh, &sample.cut), name + " build_grid");
    geometry(g);
}
} // namespace

int main(int argc, char** argv) {
    PetscSession petsc(argc, argv);
    Suite suite;
    suite.run("two-layer production grid consumes psf and splits uncut face", [] {
        const auto s = synthetic();
        const auto g = take(fv::build_grid(s.mesh, &s.cut), "partial shared face must build");
        split_faces(s, g);
    });
    suite.run("sandwich covers cut-first, uncut-first and both z orientations", [] {
        const auto s = pipeline(model(true));
        std::set<int> sides(s.cut.psf_side.begin(), s.cut.psf_side.end());
        require(sides.contains(4) && sides.contains(5), "sandwich exports opposite z sides");
        bool cut_first = false, uncut_first = false;
        for (std::size_t r = 0; r < s.cut.psf_area.size(); ++r) {
            cut_first |= s.cut.psf_elem_gid[0][r] < s.cut.psf_elem_gid[1][r];
            uncut_first |= s.cut.psf_elem_gid[1][r] < s.cut.psf_elem_gid[0][r];
        }
        require(cut_first && uncut_first, "both GID traversal orders are exercised");
        split_faces(s, take(fv::build_grid(s.mesh, &s.cut), "sandwich build_grid"));
    });
    for (int axis = 0; axis < 3; ++axis)
        for (bool high : {false, true})
            suite.run("axis=" + std::to_string(axis) + " cut_high=" + std::to_string(high), [&] {
                const auto s = axial(axis, high);
                const auto g = take(fv::build_grid(s.mesh, &s.cut), "axial split build_grid");
                split_faces(s, g);
                for (std::size_t c = 0; c < g.cv_volume.size(); ++c)
                    require(g.cv_rank[c] == s.mesh.partitioning[g.cv_elem[c]],
                            "split preserves different parent rank ownership");
            });
    suite.run("record bits are authoritative within opening tolerance", [] {
        auto s = synthetic();
        s.cut.psf_area[0] = std::nextafter(s.cut.psf_area[0], INFINITY);
        for (auto& x : s.cut.psf_centroid[0])
            x = std::nextafter(x, INFINITY);
        split_faces(s, take(fv::build_grid(s.mesh, &s.cut), "record roundoff build_grid"));
    });
    suite.run("n_psf=0 full-coverage exact Cartesian control", full_control);
    suite.run("local offsets retain the identity after concave subcell merging", [] {
        const auto f = concave_test::fixture(2);
        require(std::find(f.grid.cv_kind.begin(), f.grid.cv_kind.end(), 2) != f.grid.cv_kind.end(),
                "fixture exercises merged CVs");
        geometry(f.grid);
    });
    suite.run("uniform temperature with adiabatic embedded faces", uniform_temperature);
    suite.run("volume source balances outward boundary flux", energy_balance);
    suite.run("explicit embedded Robin h=0 equals default insulation",
              [] { embedded_robin(false); });
    suite.run("new remainder obeys positive-h embedded Robin law", [] { embedded_robin(true); });
    suite.run("missing record retains opening mismatch diagnostic", [] {
        auto s = synthetic();
        erase_record(s.cut);
        rejected(fv::build_grid(s.mesh, &s.cut), "missing record", "opening mismatch");
    });
    suite.run("record full area must be psf mismatch", [] {
        auto s = synthetic();
        s.cut.psf_area[0] = full_face(s, 0).area;
        psf_rejected(s);
    });
    suite.run("remainder below the frozen relative threshold is rejected", [] {
        auto s = synthetic();
        s.cut.psf_area[0] = full_face(s, 0).area * (1 - 5e-13);
        psf_rejected(s);
    });
    suite.run("two records cannot occupy the same uncut side", [] {
        auto s = synthetic();
        require(s.cut.cut_elem_gid.size() > 1, "multiple cut parents available");
        append_record(s.cut,
                      s.cut.cut_elem_gid.back(),
                      s.cut.psf_elem_gid[1][0],
                      s.cut.psf_side[0],
                      s.cut.psf_area[0],
                      s.cut.psf_centroid[0]);
        psf_rejected(s);
    });
    suite.run("duplicate cut GID and side must be psf mismatch", [] {
        auto s = synthetic();
        append_record(s.cut,
                      s.cut.psf_elem_gid[0][0],
                      s.cut.psf_elem_gid[1][0],
                      s.cut.psf_side[0],
                      s.cut.psf_area[0],
                      s.cut.psf_centroid[0]);
        psf_rejected(s);
    });
    for (int array = 0; array < 5; ++array)
        suite.run("inconsistent psf vector length " + std::to_string(array), [&] {
            auto s = synthetic();
            if (array < 2)
                s.cut.psf_elem_gid[array].pop_back();
            else if (array == 2)
                s.cut.psf_side.pop_back();
            else if (array == 3)
                s.cut.psf_area.pop_back();
            else
                s.cut.psf_centroid.pop_back();
            rejected(
                fv::build_grid(s.mesh, &s.cut), "inconsistent records", "inconsistent cut arrays");
        });
    for (int side : {-1, 6})
        suite.run("invalid psf side " + std::to_string(side), [&] {
            auto s = synthetic();
            s.cut.psf_side[0] = side;
            psf_rejected(s);
        });
    for (int branch = 0; branch < 2; ++branch)
        for (auto gid : {std::int64_t{-1}, std::numeric_limits<std::int64_t>::max()})
            suite.run("invalid GID branch=" + std::to_string(branch) +
                          " gid=" + std::to_string(gid),
                      [&] {
                          auto s = synthetic();
                          s.cut.psf_elem_gid[branch][0] = gid;
                          psf_rejected(s);
                      });
    suite.run("same GID on both record branches is rejected", [] {
        auto s = synthetic();
        s.cut.psf_elem_gid[1][0] = s.cut.psf_elem_gid[0][0];
        psf_rejected(s);
    });
    suite.run("record cut branch must identify a cut parent", [] {
        auto s = synthetic();
        std::swap(s.cut.psf_elem_gid[0][0], s.cut.psf_elem_gid[1][0]);
        s.cut.psf_side[0] ^= 1;
        psf_rejected(s);
    });
    suite.run("record neighbor must be uncut", [] {
        auto s = synthetic();
        require(s.cut.cut_elem_gid.size() > 1, "multiple cut parents available");
        s.cut.psf_elem_gid[1][0] = s.cut.cut_elem_gid.back();
        psf_rejected(s);
    });
    suite.run("record neighbor must not be void", [] {
        auto s = synthetic();
        s.cut.void_elem.push_back(static_cast<mesh::Local>(element(s, s.cut.psf_elem_gid[1][0])));
        psf_rejected(s);
    });
    suite.run("record neighbor must be adjacent across specified side", [] {
        auto s = synthetic();
        s.cut.psf_side[0] ^= 1;
        psf_rejected(s);
    });
    suite.run("unconsumed record without cut opening is rejected",
              [] { psf_rejected(axial(0, false, true)); });
    for (double invalid : {0.,
                           -1.,
                           std::numeric_limits<double>::infinity(),
                           -std::numeric_limits<double>::infinity(),
                           std::numeric_limits<double>::quiet_NaN()})
        suite.run("nonpositive or nonfinite record area " + std::to_string(invalid), [&] {
            auto s = synthetic();
            s.cut.psf_area[0] = invalid;
            psf_rejected(s);
        });
    for (int d = 0; d < 3; ++d)
        for (double invalid : {std::numeric_limits<double>::infinity(),
                               -std::numeric_limits<double>::infinity(),
                               std::numeric_limits<double>::quiet_NaN()})
            suite.run("nonfinite record centroid axis=" + std::to_string(d) +
                          " value=" + std::to_string(invalid),
                      [&] {
                          auto s = synthetic();
                          s.cut.psf_centroid[0][d] = invalid;
                          psf_rejected(s);
                      });
    suite.run("cut-side area inconsistent with record retains opening mismatch", [] {
        auto s = synthetic();
        s.cut.psf_area[0] *= .9;
        rejected(fv::build_grid(s.mesh, &s.cut), "cut-side self check", "opening mismatch");
    });
    suite.run("cut-side centroid inconsistent with record retains opening mismatch", [] {
        auto s = synthetic();
        s.cut.psf_centroid[0][0] += .0001;
        rejected(
            fv::build_grid(s.mesh, &s.cut), "cut-side centroid self check", "opening mismatch");
    });
    suite.run("cut-cut unequal openings without record remain unsupported", [] {
        Sample s{boxes({{0, 1}, {0, 1}, {0, 1, 2}}), {}};
        append_sub_box(s.cut, s.mesh, 0, {0, 0, 0}, {.625, 1, 1});
        append_sub_box(s.cut, s.mesh, 1, {0, 0, 1}, {.75, 1, 2});
        require(s.cut.psf_area.empty(), "cut-cut has no shared-face records");
        rejected(fv::build_grid(s.mesh, &s.cut), "unequal cut-cut openings", "opening mismatch");
    });
    for (const auto* name : {"l_shape", "v_shape", "r_shape", "l1_corner", "chamfer_lid_octagon"})
        suite.run(std::string("fixture input/") + name, [=] { fixture(name); });
    return suite.finish();
}
