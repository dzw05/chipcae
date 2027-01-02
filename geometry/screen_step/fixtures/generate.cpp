#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeWedge.hxx>
#include <BRep_Builder.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <STEPControl_Writer.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <filesystem>
#include <gp_Ax1.hxx>
#include <stdexcept>
#include <string>
// Synthetic dimensions in mm. STEP import returns metres; expectations are literal um.
void generate(const std::filesystem::path& path, const std::string& kind) {
    TopoDS_Compound assembly;
    BRep_Builder builder;
    builder.MakeCompound(assembly);
    auto shape = BRepPrimAPI_MakeBox(gp_Pnt(0.08, 0, 0), 0.08, 0.16, 0.08).Shape();
    if (kind == "cylinder")
        shape = BRepPrimAPI_MakeCylinder(0.04, 0.08).Shape();
    if (kind == "rotation") {
        gp_Trsf transform;
        transform.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 0.3);
        shape = BRepBuilderAPI_Transform(shape, transform, true).Shape();
    }
    if (kind == "slanted")
        shape = BRepPrimAPI_MakeWedge(0.08, 0.16, 0.08, 0.04).Shape();
    if (kind == "chamfer") {
        BRepFilletAPI_MakeChamfer chamfer(shape);
        TopExp_Explorer edges(shape, TopAbs_EDGE);
        chamfer.Add(0.01, TopoDS::Edge(edges.Current()));
        shape = chamfer.Shape();
    }
    if (kind == "hole")
        shape = BRepAlgoAPI_Cut(shape,
                                BRepPrimAPI_MakeCylinder(
                                    gp_Ax2(gp_Pnt(0.12, 0.08, 0), gp_Dir(0, 0, 1)), 0.01, 0.08)
                                    .Shape())
                    .Shape();
    if (kind == "nested") {
        Handle(TDocStd_Document) document;
        XCAFApp_Application::GetApplication()->NewDocument("MDTV-XCAF", document);
        auto tool = XCAFDoc_DocumentTool::ShapeTool(document->Main());
        auto root = tool->NewShape();
        auto inner = tool->NewShape();
        auto block = tool->AddShape(shape, false);
        auto shared = tool->AddShape(BRepPrimAPI_MakeBox(0.16, 0.16, 0.08).Shape(), false);
        TDataStd_Name::Set(root, "root");
        TDataStd_Name::Set(inner, "inner");
        gp_Trsf a;
        a.SetTranslation(gp_Vec(-0.08, 0, 0));
        auto b = tool->AddComponent(inner, block, TopLoc_Location(a));
        TDataStd_Name::Set(b, "B17");
        a.SetTranslation(gp_Vec(-0.08, 0, 0.08));
        b = tool->AddComponent(inner, shared, TopLoc_Location(a));
        TDataStd_Name::Set(b, "D1");
        a.SetTranslation(gp_Vec(0.08, 0, 0.08));
        b = tool->AddComponent(inner, shared, TopLoc_Location(a));
        TDataStd_Name::Set(b, "D2");
        a.SetTranslation(gp_Vec(0.08, 0, 0));
        tool->AddComponent(root, inner, TopLoc_Location(a));
        tool->UpdateAssemblies();
        STEPCAFControl_Writer writer;
        writer.SetNameMode(true);
        if (!writer.Transfer(document, STEPControl_AsIs) ||
            writer.Write(path.string().c_str()) != IFSelect_RetDone)
            throw std::runtime_error("nested fixture write failed");
        return;
    }
    if (kind == "orthogonal") {
        gp_Trsf rotation;
        rotation.SetValues(-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0);
        shape = BRepBuilderAPI_Transform(shape, rotation, true).Shape();
    }
    builder.Add(assembly, shape);
    builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0.08), 0.16, 0.16, 0.08).Shape());
    builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(0.16, 0, 0.08), 0.16, 0.16, 0.08).Shape());
    STEPControl_Writer writer;
    if (writer.Transfer(assembly, STEPControl_AsIs) != IFSelect_RetDone ||
        writer.Write(path.string().c_str()) != IFSelect_RetDone)
        throw std::runtime_error("synthetic STEP generation failed");
}
