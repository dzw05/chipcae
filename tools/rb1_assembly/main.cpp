#include "../../geometry/src/step_inspection.hpp"
#include "chipcae/io/file_sha256.hpp"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TDataStd_Name.hxx>
#include <TopExp_Explorer.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <jsoncons/json.hpp>
#include <jsoncons/json_cursor.hpp>
#include <map>
#include <set>

namespace {
using J = jsoncons::json;
using V = std::array<double, 3>;
void need(bool ok, const std::string& why) {
    if (!ok)
        throw std::runtime_error(why);
}
bool close(double a, double b) {
    return std::abs(a - b) <= 1e-14 + 5.5e-6 * std::max(std::abs(a), std::abs(b));
}
void keys(const J& j, std::initializer_list<std::string_view> names) {
    need(j.is_object() && j.size() == names.size(), "unknown/missing field");
    for (auto n : names)
        need(j.contains(n), "missing field: " + std::string(n));
}
J read(const std::filesystem::path& path) {
    need(std::filesystem::file_size(path) <= 1024 * 1024, "oversized JSON");
    std::ifstream in(path);
    need(bool(in), "cannot open JSON");
    std::string bytes{std::istreambuf_iterator<char>(in), {}};
    need(!in.bad(), "cannot read JSON");
    jsoncons::json_string_cursor c(bytes);
    std::vector<std::set<std::string>> seen;
    for (; !c.done(); c.next()) {
        using E = jsoncons::staj_event_type;
        const auto& e = c.current();
        if (e.event_type() == E::begin_object)
            seen.emplace_back();
        else if (e.event_type() == E::end_object)
            seen.pop_back();
        else if (e.event_type() == E::key)
            need(seen.back().insert(e.get<std::string>()).second, "duplicate JSON key");
    }
    return J::parse(bytes);
}
V triple(const J& j) {
    need(j.is_array() && j.size() == 3, "expected xyz");
    V v{};
    for (std::size_t d = 0; d < 3; ++d) {
        need(j[d].is_number(), "coordinate not numeric");
        v[d] = j[d].as<double>();
        need(std::isfinite(v[d]), "nonfinite coordinate");
    }
    return v;
}
J vec(V v) {
    J j = J::array();
    for (auto x : v)
        j.push_back(x);
    return j;
}
J source(const std::filesystem::path& p) {
    auto h = chipcae::io::file_sha256(p);
    need(bool(h), "cannot hash source");
    J j;
    j["path"] = std::filesystem::absolute(p).string();
    j["sha256"] = h->hex;
    return j;
}
std::string name(const TDF_Label& l) {
    Handle(TDataStd_Name) a;
    need(l.FindAttribute(TDataStd_Name::GetID(), a), "unnamed STEP body");
    const auto& t = a->Get();
    std::string s(static_cast<std::size_t>(t.LengthOfCString()) + 1, '\0');
    char* p = s.data();
    s.resize(static_cast<std::size_t>(t.ToUTF8CString(p)));
    return s;
}
struct Body {
    std::string id, role;
    TopoDS_Shape shape;
    V lo{}, hi{};
    double volume = 0, k = 0;
};
Body measure(TopoDS_Shape s) {
    Body b;
    b.shape = s;
    Bnd_Box box;
    BRepBndLib::AddOptimal(s, box, false, false);
    need(!box.IsVoid() && !box.IsOpen(), "unbounded shape");
    box.Get(b.lo[0], b.lo[1], b.lo[2], b.hi[0], b.hi[1], b.hi[2]);
    GProp_GProps props;
    BRepGProp::VolumeProperties(s, props);
    b.volume = std::abs(props.Mass());
    double volume = 1;
    for (std::size_t d = 0; d < 3; ++d) {
        need(std::isfinite(b.lo[d]) && std::isfinite(b.hi[d]) && b.hi[d] > b.lo[d],
             "invalid bounds");
        volume *= b.hi[d] - b.lo[d];
    }
    need(std::isfinite(b.volume) && b.volume > 0 && close(b.volume, volume),
         "noncuboid/invalid volume");
    return b;
}
// SI topology from the production reader. Face ordinals refer to its preserved shapes.
J contact(const Body& a, const Body& b, V placement, J& evidence) {
    BRepExtrema_DistShapeShape dist(a.shape, b.shape);
    need(dist.IsDone(), "distance failed");
    double area = 0;
    J faces = J::array();
    std::size_t ai = 0;
    for (TopExp_Explorer i(a.shape, TopAbs_FACE); i.More(); i.Next(), ++ai) {
        std::size_t bi = 0;
        for (TopExp_Explorer j(b.shape, TopAbs_FACE); j.More(); j.Next(), ++bi) {
            BRepAlgoAPI_Common common(i.Current(), j.Current());
            need(common.IsDone(), "common face failed");
            GProp_GProps p;
            BRepGProp::SurfaceProperties(common.Shape(), p);
            double ar = std::abs(p.Mass());
            if (ar > 1e-16) {
                J f;
                f["a_face"] = ai;
                f["b_face"] = bi;
                f["area_m2"] = ar;
                faces.push_back(f);
                area += ar;
            }
        }
    }
    J ev;
    ev["a"] = a.id;
    ev["b"] = b.id;
    ev["distance_m"] = dist.Value();
    ev["area_m2"] = area;
    ev["face_pairs"] = faces;
    evidence.push_back(ev);
    if (area <= 1e-16)
        return J::null();
    need(dist.Value() <= 1e-10, "positive-area contact has nonzero gap");
    V lo{}, hi{};
    int axis = -1;
    double rectangle = 1;
    for (std::size_t d = 0; d < 3; ++d) {
        lo[d] = std::max(a.lo[d], b.lo[d]);
        hi[d] = std::min(a.hi[d], b.hi[d]);
        if (std::abs(hi[d] - lo[d]) <= 1e-10) {
            need(axis < 0, "edge/point contact");
            axis = static_cast<int>(d);
            hi[d] = lo[d];
        } else {
            need(hi[d] > lo[d], "invalid face rectangle");
            rectangle *= hi[d] - lo[d];
        }
        lo[d] += placement[d];
        hi[d] += placement[d];
    }
    need(axis >= 0 && close(rectangle, area), "measured face area does not match rectangle");
    J c;
    c["a"] = a.id;
    c["b"] = b.id;
    c["axis"] = axis;
    c["coordinate_m"] = lo[static_cast<std::size_t>(axis)];
    c["lo_m"] = vec(lo);
    c["hi_m"] = vec(hi);
    c["area_m2"] = area;
    c["distance_m"] = dist.Value();
    return c;
}
void write(const std::filesystem::path& p, const J& j) {
    need(!std::filesystem::exists(p), "output exists");
    std::ofstream f(p);
    f << pretty_print(j) << '\n';
    f.close();
    need(bool(f), "write failed");
    need(read(p) == j, "JSON disk readback mismatch");
}
void binding(const J& j, std::set<std::string>& ids, std::set<std::string>& roles) {
    keys(j, {"id", "role", "step_body", "k_W_mK"});
    auto id = j.at("id").as<std::string>(), r = j.at("role").as<std::string>();
    need(!id.empty() && ids.insert(id).second, "duplicate/empty body id");
    need((r == "silicon" || r == "tim" || r == "lid" || r == "adhesive") && roles.insert(r).second,
         "unknown/duplicate role");
    need(!j.at("step_body").as<std::string>().empty(), "empty STEP path");
    need(j.at("k_W_mK").is_number(), "conductivity not numeric");
    auto k = j.at("k_W_mK").as<double>();
    need(std::isfinite(k) && k > 0, "invalid conductivity");
}
void self_test() {
    const auto a = measure(BRepPrimAPI_MakeBox(1, 1, 1).Shape());
    auto b = measure(BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 1), 1, 1, 1).Shape());
    J ev = J::array();
    need(close(contact(a, b, {}, ev).at("area_m2").as<double>(), 1), "face positive");
    b = measure(BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 2), 1, 1, 1).Shape());
    need(contact(a, b, {}, ev).is_null(), "gap negative");
    b = measure(BRepPrimAPI_MakeBox(gp_Pnt(1, 0, 1), 1, 1, 1).Shape());
    need(contact(a, b, {}, ev).is_null(), "edge negative");
    J j = J::parse(R"({"id":"s","role":"silicon","step_body":"a/s","k_W_mK":148})");
    std::set<std::string> ids, roles;
    binding(j, ids, roles);
    auto reject = [&](J bad) {
        try {
            binding(bad, ids, roles);
        } catch (const std::exception&) {
            return;
        }
        throw std::runtime_error("negative accepted");
    };
    reject(j);
    j["id"] = "new";
    j["role"] = "unknown";
    reject(j);
    j["role"] = "tim";
    j["k_W_mK"] = -1;
    reject(j);
    j["extra"] = 0;
    reject(j);
    std::cout << "PASS contact, gap, edge, bindings; duplicate/unknown/negative/extra rejected\n";
}
int run(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--self-test") {
        self_test();
        return 0;
    }
    need(argc == 4,
         "usage: chipcae_assembly_export config.json assembly.json face-evidence.json | --measure "
         "config.json face-evidence.json");
    const bool measurement_only = std::string(argv[1]) == "--measure";
    const auto config_path = measurement_only ? argv[2] : argv[1];
    const auto cfg = read(config_path);
    keys(cfg,
         {"source_step",
          "source_board",
          "source_materials",
          "mapped_problem",
          "placement_m",
          "scales_m",
          "lower_gap_m",
          "bindings"});
    const auto base = std::filesystem::absolute(config_path).parent_path();
    auto path = [&](const char* key) {
        return (base / cfg.at(key).as<std::string>()).lexically_normal();
    };
    J out;
    out["schema"] = "chipcae.rb1-assembly/1";
    out["units"] = "m";
    for (auto key : {"source_step", "source_board", "source_materials"})
        out[key] = source(path(key));
    if (!measurement_only)
        out["mapped_sha256"] = source(path("mapped_problem")).at("sha256");
    auto placement = triple(cfg.at("placement_m"));
    out["placement_m"] = vec(placement);
    const auto& scales = cfg.at("scales_m");
    need(scales.is_array() && scales.size() == 4, "four import scales required");
    chipcae::geometry::ImportScales context{scales[0].as<double>(),
                                            scales[1].as<double>(),
                                            scales[2].as<double>(),
                                            scales[3].as<double>()};
    auto tol = chipcae::geometry::compute_tolerances(context, {});
    need(bool(tol), "invalid scales");
    auto imported =
        chipcae::geometry::import_step(path("source_step"), {tol.value(), context.h_xy});
    for (const auto& d : imported.defects) {
        std::cerr << "STEP diagnostic " << d.defect_id << ' ' << d.body_name << ' ' << d.status
                  << '\n';
        need(d.tier != chipcae::geometry::Tier::C && d.tier != chipcae::geometry::Tier::B,
             "unaccepted STEP diagnostic");
    }
    auto tool = XCAFDoc_DocumentTool::ShapeTool(imported.source->document->Main());
    TDF_LabelSequence roots;
    tool->GetFreeShapes(roots);
    std::map<std::string, Body> measured;
    std::vector<std::string> ordered;
    std::function<void(TDF_Label, std::string, TopLoc_Location)> visit;
    visit = [&](TDF_Label l, std::string prefix, TopLoc_Location parent) {
        auto p = prefix.empty() ? name(l) : prefix + '/' + name(l);
        auto def = l;
        auto loc = parent;
        if (tool->IsReference(l)) {
            tool->GetReferredShape(l, def);
            loc = parent * tool->GetLocation(l);
        }
        TDF_LabelSequence children;
        if (tool->GetComponents(def, children)) {
            for (int i = 1; i <= children.Length(); ++i)
                visit(children(i), p, loc);
            return;
        }
        need(measured.emplace(p, measure(tool->GetShape(def).Moved(loc))).second,
             "duplicate STEP path");
        ordered.push_back(p);
    };
    for (int i = 1; i <= roots.Length(); ++i)
        visit(roots(i), "", {});
    need(ordered == imported.body_names, "production enumeration mismatch");
    std::vector<Body> bodies;
    std::set<std::string> ids, roles, paths;
    out["bodies"] = J::array();
    for (const auto& bind : cfg.at("bindings").array_range()) {
        binding(bind, ids, roles);
        auto p = bind.at("step_body").as<std::string>();
        need(paths.insert(p).second, "duplicate STEP binding");
        need(measured.contains(p), "missing STEP body");
        auto b = measured.at(p);
        b.id = bind.at("id").as<std::string>();
        b.role = bind.at("role").as<std::string>();
        b.k = bind.at("k_W_mK").as<double>();
        J j;
        j["id"] = b.id;
        j["role"] = b.role;
        j["lo_m"] = vec(b.lo);
        j["hi_m"] = vec(b.hi);
        j["volume_m3"] = b.volume;
        j["k_W_mK"] = b.k;
        out["bodies"].push_back(j);
        bodies.push_back(b);
    }
    need(paths.size() == measured.size(), "unbound STEP body");
    for (auto role : {"silicon", "tim", "lid", "adhesive"})
        need(roles.contains(role), "missing role");
    J evidence;
    evidence["pairs"] = J::array();
    evidence["binding_config"] = source(config_path);
    evidence["source_step"] = out.at("source_step");
    out["contacts"] = J::array();
    std::set<std::pair<std::string, std::string>> connected;
    for (std::size_t i = 0; i < bodies.size(); ++i)
        for (std::size_t j = i + 1; j < bodies.size(); ++j) {
            const auto& a = bodies[i];
            const auto& b = bodies[j];
            double overlap = 1;
            for (std::size_t d = 0; d < 3; ++d)
                overlap *= std::max(0., std::min(a.hi[d], b.hi[d]) - std::max(a.lo[d], b.lo[d]));
            need(overlap <= 1e-20, "overlapping solids");
            auto c = contact(a, b, placement, evidence["pairs"]);
            if (!c.is_null()) {
                out["contacts"].push_back(c);
                connected.insert(std::minmax(a.role, b.role));
            }
        }
    need(connected.contains(std::minmax(std::string("silicon"), std::string("tim"))) &&
             connected.contains(std::minmax(std::string("tim"), std::string("lid"))),
         "missing upper contact");
    double gap = cfg.at("lower_gap_m").as<double>();
    need(std::isfinite(gap) && gap > 0, "invalid lower gap");
    J lower;
    lower["kind"] = "air_gap";
    lower["material_ref"] = "air_opening_reg";
    lower["k_W_mK"] = 0.02551;
    lower["gap_m"] = gap;
    out["lower_path"] = lower;
    for (auto key : {"source_step", "source_board", "source_materials"})
        need(out.at(key) == source(path(key)), "source changed while exporting");
    if (!measurement_only)
        need(out.at("mapped_sha256") == source(path("mapped_problem")).at("sha256"),
             "mapped changed");
    evidence["assembly"] = out;
    evidence["status"] = measurement_only ? "MEASURED_UNBOUND_NOT_SOLVER_INPUT" : "BOUND";
    evidence["notice"] = "真实几何、假设工况，仅验证流程，不能认定实际温度。";
    write(argv[3], evidence);
    if (measurement_only) {
        std::cout << "STEP measurement disk_readback=PASS; formal mapped binding still required\n";
        return 0;
    }
    write(argv[2], out);
    std::cout << "assembly_sha256=" << source(argv[2]).at("sha256") << " bodies=" << bodies.size()
              << " contacts=" << out.at("contacts").size() << " disk_readback=PASS\n";
    return 0;
}
} // namespace
int main(int argc, char** argv) try { return run(argc, argv); } catch (const Standard_Failure& e) {
    std::cerr << e.GetMessageString() << '\n';
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
