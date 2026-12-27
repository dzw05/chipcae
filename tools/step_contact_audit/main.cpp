#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <STEPControl_Reader.hxx>
#include <Standard_Version.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Shape.hxx>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Independent OCCT measurement. STEPControl uses millimetres; output is SI.
// Face intersection is measured separately from distance: zero distance alone
// cannot distinguish point, edge and area contact.
struct Contact {
    double distance_mm;
    double area_mm2;
};
Contact measure(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    BRepExtrema_DistShapeShape distance(a, b);
    if (!distance.IsDone())
        throw std::runtime_error("distance operation failed");
    double area = 0;
    for (TopExp_Explorer i(a, TopAbs_FACE); i.More(); i.Next()) {
        for (TopExp_Explorer j(b, TopAbs_FACE); j.More(); j.Next()) {
            BRepAlgoAPI_Common common(i.Current(), j.Current());
            if (!common.IsDone())
                throw std::runtime_error("face intersection failed");
            GProp_GProps p;
            BRepGProp::SurfaceProperties(common.Shape(), p);
            area += std::abs(p.Mass());
        }
    }
    return {distance.Value(), area};
}
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--self-test") {
            const auto a = BRepPrimAPI_MakeBox(1, 1, 1).Shape();
            const auto touch = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 1), 1, 1, 1).Shape();
            const auto gap = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 2), 1, 1, 1).Shape();
            const auto edge = BRepPrimAPI_MakeBox(gp_Pnt(1, 0, 1), 1, 1, 1).Shape();
            const auto t = measure(a, touch), g = measure(a, gap), e = measure(a, edge);
            if (std::abs(t.distance_mm) > 1e-10 || std::abs(t.area_mm2 - 1) > 1e-10 ||
                std::abs(g.distance_mm - 1) > 1e-10 || g.area_mm2 > 1e-10 ||
                e.distance_mm > 1e-10 || e.area_mm2 > 1e-10)
                throw std::runtime_error("contact/gap/edge self-test failed");
            std::cout << "PASS face area, separated solids, edge-only contact\n";
            return 0;
        }
        if (argc != 2)
            throw std::runtime_error("usage: step_contact_audit input.step | --self-test");
        STEPControl_Reader reader;
        if (reader.ReadFile(argv[1]) != IFSelect_RetDone || !reader.TransferRoots())
            throw std::runtime_error("STEP transfer failed");
        std::vector<TopoDS_Shape> solids;
        std::cout << std::setprecision(17) << "OCCT " << OCC_VERSION_COMPLETE << '\n';
        for (TopExp_Explorer i(reader.OneShape(), TopAbs_SOLID); i.More(); i.Next()) {
            solids.push_back(i.Current());
            Bnd_Box box;
            BRepBndLib::AddOptimal(i.Current(), box, false, false);
            double x, y, z, X, Y, Z;
            box.Get(x, y, z, X, Y, Z);
            GProp_GProps p;
            BRepGProp::VolumeProperties(i.Current(), p);
            std::cout << "SOLID " << solids.size() - 1 << " bbox_m " << x * .001 << ' ' << y * .001
                      << ' ' << z * .001 << ' ' << X * .001 << ' ' << Y * .001 << ' ' << Z * .001
                      << " volume_m3 " << std::abs(p.Mass()) * 1e-9 << '\n';
        }
        for (std::size_t i = 0; i < solids.size(); ++i) {
            for (std::size_t j = i + 1; j < solids.size(); ++j) {
                const auto c = measure(solids[i], solids[j]);
                std::cout << "PAIR " << i << ' ' << j << " distance_m " << c.distance_mm * .001
                          << " common_face_area_m2 " << c.area_mm2 * 1e-6 << '\n';
            }
        }
        return 0;
    } catch (const Standard_Failure& e) {
        std::cerr << e.GetMessageString() << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
    }
    return 1;
}
