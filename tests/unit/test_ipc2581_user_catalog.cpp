#include "chipcae/geometry/ecad/ipc2581.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

namespace ecad = chipcae::geometry::ecad;
namespace {
struct Fixture {
    std::filesystem::path dir;
    Fixture() {
        std::random_device r;
        do {
            dir = std::filesystem::temp_directory_path() /
                  ("ipc-user-catalog-" + std::to_string(r()));
        } while (!std::filesystem::create_directory(dir));
    }
    ~Fixture() { std::filesystem::remove_all(dir); }
};
void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
std::string replace(std::string s, const std::string& a, const std::string& b) {
    s.replace(s.find(a), a.size(), b);
    return s;
}
const std::string dictionary =
    "<DictionaryUser units='MILLIMETER'><EntryUser id='U'><UserSpecial>"
    "<Circle diameter='0.1'><LineDesc lineWidth='0.1' lineEnd='ROUND'/>"
    "<FillDesc fillProperty='HOLLOW'/></Circle></UserSpecial></EntryUser></DictionaryUser>";
ecad::EcadModel read(const std::string& dict, const std::string& layer = "F.Cu") {
    Fixture f;
    const auto path = f.dir / "board.xml";
    {
        std::ofstream out(path);
        out << "<IPC-2581><CadHeader units='MILLIMETER'/><CadData>"
               "<Layer name='F.Cu' layerFunction='CONDUCTOR'/>"
               "<Stackup><StackupGroup><StackupLayer layerOrGroupRef='F.Cu' thickness='0.035'/>"
               "</StackupGroup></Stackup>"
            << dict << "<PadStackDef name='P'><PadstackPadDef layerRef='" << layer
            << "'><Location x='0' y='0'/><UserPrimitiveRef id='U'/></PadstackPadDef>"
               "</PadStackDef><Step name='test'><LayerFeature layerRef='F.Cu'><Set>"
               "<Pad padstackDefRef='P'><Location x='1' y='1'/></Pad>"
               "</Set></LayerFeature></Step></CadData></IPC-2581>";
    }
    auto result = ecad::read_ipc2581(path);
    check(bool(result), "reader failed");
    return std::move(result.model);
}
bool registered(const ecad::EcadModel& m, const std::string& element) {
    for (const auto& u : m.report.unsupported)
        if (u.element == element)
            return u.line > 0 && u.context == "user-geometry-catalog";
    throw std::runtime_error("source diagnostic missing: " + element);
}
} // namespace
int main() {
    try {
        const auto good = read(dictionary);
        check(registered(good, "EntryUser"), "consumed user entry lacks geometry proof");
        check(registered(good, "DictionaryUser"), "consumed user dictionary lacks proof");
        check(!good.layers.front().polygons.empty(), "physical user circle not emitted");
        for (const auto& bad :
             {replace(dictionary, "MILLIMETER", "INCH"),
              replace(dictionary, "<DictionaryUser ", "<DictionaryUser mystery='1' "),
              replace(dictionary, "<EntryUser ", "<EntryUser mystery='1' "),
              replace(dictionary, "<UserSpecial>", "<UserSpecial mystery='1'>"),
              replace(dictionary, "<Circle ", "<Circle mystery='1' "),
              replace(dictionary, "<LineDesc ", "<LineDesc mystery='1' "),
              replace(dictionary, "<FillDesc ", "<FillDesc mystery='1' "),
              replace(dictionary, "lineEnd='ROUND'", "lineEnd='UNKNOWN'"),
              replace(dictionary, "</Circle>", "<LineDesc lineWidth='0.1'/></Circle>"),
              replace(dictionary, "</Circle>", "<FillDesc fillProperty='FILL'/></Circle>"),
              replace(dictionary, "</UserSpecial>", "<Unknown/></UserSpecial>"),
              replace(dictionary,
                      "</DictionaryUser>",
                      "<EntryUser id='U'><UserSpecial/></EntryUser></DictionaryUser>")}) {
            const auto m = read(bad);
            check(!registered(m, "EntryUser"), "invalid user entry registered");
            check(!registered(m, "DictionaryUser"), "invalid user dictionary registered");
        }
        const auto unmatched = read(dictionary, "B.Cu");
        check(!registered(unmatched, "EntryUser"), "unused geometry registered");
        check(!registered(unmatched, "DictionaryUser"), "unused dictionary registered");
        std::cout << "PASS user catalog consumed geometry and rejection controls\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
