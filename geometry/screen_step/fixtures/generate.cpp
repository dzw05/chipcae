#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeWedge.hxx>
#include <BRep_Builder.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <STEPControl_Writer.hxx>
#include <TopoDS_Compound.hxx>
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
    if (kind == "chamfer")
        shape = BRepAlgoAPI_Cut(shape,
                                BRepPrimAPI_MakeCylinder(
                                    gp_Ax2(gp_Pnt(0.08, 0, 0), gp_Dir(0, 0, 1)), 0.02, 0.08)
                                    .Shape())
                    .Shape();
    builder.Add(assembly, shape);
    builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0.08), 0.16, 0.16, 0.08).Shape());
    builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(0.16, 0, 0.08), 0.16, 0.16, 0.08).Shape());
    STEPControl_Writer writer;
    if (writer.Transfer(assembly, STEPControl_AsIs) != IFSelect_RetDone ||
        writer.Write(path.string().c_str()) != IFSelect_RetDone)
        throw std::runtime_error("synthetic STEP generation failed");
}
