#include "chipcae/screen_step/import_v1.hpp"
#include "step_inspection.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <TDF_LabelSequence.hxx>
#include <TDataStd_Name.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <algorithm>
#include <cmath>
#include <functional>
#include <gp_Pln.hxx>
#include <limits>
#include <set>
namespace chipcae::screen_step {
namespace {
namespace detail = geometry::detail;
TopoDS_Shape body_shape(const detail::StepShape& source, std::string_view body) {
    if (source.document.IsNull()) {
        BRep_Builder builder;
        TopoDS_Compound shape;
        builder.MakeCompound(shape);
        bool found = false;
        for (int i = 1; i <= source.faces.Extent(); ++i)
            if (static_cast<std::size_t>(i) <= source.names.size() && source.names[i - 1] == body) {
                builder.Add(shape, source.faces(i));
                found = true;
            }
        return found ? TopoDS_Shape(shape) : TopoDS_Shape{};
    }
    auto tool = XCAFDoc_DocumentTool::ShapeTool(source.document->Main());
    TopoDS_Shape result;
    std::function<void(TDF_Label, std::string, TopLoc_Location)> visit;
    visit = [&](TDF_Label label, std::string prefix, TopLoc_Location parent) {
        Handle(TDataStd_Name) name;
        std::string text = "unnamed";
        if (label.FindAttribute(TDataStd_Name::GetID(), name)) {
            text.resize(static_cast<std::size_t>(name->Get().LengthOfCString()) + 1);
            char* ptr = text.data();
            text.resize(static_cast<std::size_t>(name->Get().ToUTF8CString(ptr)));
        }
        auto path = prefix.empty() ? text : prefix + "/" + text;
        auto definition = label;
        auto location = parent;
        if (tool->IsReference(label)) {
            tool->GetReferredShape(label, definition);
            location = parent * tool->GetLocation(label);
        }
        TDF_LabelSequence children;
        if (tool->GetComponents(definition, children)) {
            for (int i = 1; i <= children.Length(); ++i)
                visit(children(i), path, location);
        } else if (path == body)
            result = tool->GetShape(definition).Moved(location);
    };
    TDF_LabelSequence roots;
    tool->GetFreeShapes(roots);
    for (int i = 1; i <= roots.Length(); ++i)
        visit(roots(i), "", TopLoc_Location());
    return result;
}
} // namespace
ResultV1 recognize_boxes(const ImportRequestV1& r) {
    if (!r.imported.source)
        return {"INPUT_INVALID", {}, {}, false};
    if (r.objects.size() != r.imported.body_names.size())
        return {"INPUT_INVALID", {}, {}, false};
    std::set<std::string> paths, ids;
    for (const auto& o : r.objects) {
        if (o.id.empty() || !ids.insert(o.id).second || !paths.insert(o.occurrence).second ||
            std::count(r.imported.body_names.begin(), r.imported.body_names.end(), o.occurrence) !=
                1)
            return {"INPUT_INVALID", {}, {}, false};
    }
    ResultV1 out{"OK", {}, {}, false};
    for (const auto& o : r.objects) {
        auto shape = body_shape(*r.imported.source, o.occurrence);
        if (shape.IsNull())
            return {"INPUT_INVALID", {}, {}, false};
        TopTools_IndexedMapOfShape solids, faces, edges, vertices;
        TopExp::MapShapes(shape, TopAbs_SOLID, solids);
        TopExp::MapShapes(shape, TopAbs_FACE, faces);
        TopExp::MapShapes(shape, TopAbs_EDGE, edges);
        TopExp::MapShapes(shape, TopAbs_VERTEX, vertices);
        if (solids.Extent() != 1 || faces.Extent() != 6 || edges.Extent() != 12 ||
            vertices.Extent() != 8 || !BRepCheck_Analyzer(shape).IsValid())
            return {"UNSUPPORTED", {}, {}, false};
        for (int f = 1; f <= faces.Extent(); ++f) {
            BRepAdaptor_Surface s(TopoDS::Face(faces(f)));
            if (s.GetType() != GeomAbs_Plane)
                return {"UNSUPPORTED", {}, {}, false};
            auto n = s.Plane().Axis().Direction();
            if (!((std::abs(n.X()) == 1 && n.Y() == 0 && n.Z() == 0) ||
                  (std::abs(n.Y()) == 1 && n.X() == 0 && n.Z() == 0) ||
                  (std::abs(n.Z()) == 1 && n.X() == 0 && n.Y() == 0)))
                return {"UNSUPPORTED", {}, {}, false};
        }
        for (int e = 1; e <= edges.Extent(); ++e)
            if (BRepAdaptor_Curve(TopoDS::Edge(edges(e))).GetType() != GeomAbs_Line)
                return {"UNSUPPORTED", {}, {}, false};
        auto box = o;
        box.bounds_um = {INFINITY, -INFINITY, INFINITY, -INFINITY, INFINITY, -INFINITY};
        for (int v = 1; v <= vertices.Extent(); ++v) {
            auto p = BRep_Tool::Pnt(TopoDS::Vertex(vertices(v)));
            for (std::size_t d = 0; d < 3; ++d) {
                double x = p.Coord(static_cast<int>(d) + 1) * 1000000;
                if (!std::isfinite(x) || std::trunc(x) != x)
                    return {"UNVERIFIED", {}, {}, false};
                box.bounds_um[2 * d] = std::min(box.bounds_um[2 * d], x);
                box.bounds_um[2 * d + 1] = std::max(box.bounds_um[2 * d + 1], x);
            }
        }
        out.boxes.push_back(box);
    }
    return out;
}
} // namespace chipcae::screen_step
