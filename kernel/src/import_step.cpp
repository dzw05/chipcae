#include "import_common.hpp"
#include "step_boxes.hpp"

#include <iostream>

#ifdef CHIPCAE_ENABLE_OCCT
#include "../../geometry/src/step_inspection.hpp"

#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Version.hxx>
#include <TDataStd_Name.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#endif

namespace chipcae::importer {
int run_step(const ImportOptions& options) {
    const auto& report = options.report;
    write_defects(report, "IMPORT_REJECTED", "STEP import is unavailable in this build");
    std::cerr << "IMPORT_REJECTED: STEP importer is unavailable\n";
    return CliExit::import_rejected;
}

#ifdef CHIPCAE_ENABLE_OCCT
namespace {
std::string quote(const std::string& value) {
    std::ostringstream out;
    out << '"';
    for (const unsigned char c : value) {
        if (c == '"' || c == '\\')
            out << '\\' << c;
        else if (c < 0x20)
            out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(c);
        else
            out << c;
    }
    return out.str() + '"';
}
std::string name(const TDF_Label& label) {
    Handle(TDataStd_Name) attribute;
    if (!label.FindAttribute(TDataStd_Name::GetID(), attribute))
        return "unnamed";
    const auto& text = attribute->Get();
    std::string utf8(static_cast<std::size_t>(text.LengthOfCString()) + 1, '\0');
    char* pointer = utf8.data();
    utf8.resize(static_cast<std::size_t>(text.ToUTF8CString(pointer)));
    return utf8;
}
} // namespace
#endif

int run_step_boxes(const ImportOptions& options, const std::string& scales) {
#ifndef CHIPCAE_ENABLE_OCCT
    (void)scales;
    return run_step(options);
#else
    using namespace geometry;
    ImportScales context;
    char a = 0, b = 0, c = 0;
    std::istringstream input(scales);
    input.imbue(std::locale::classic());
    if (!(input >> context.L >> a >> context.t_min >> b >> context.h_xy >> c >> context.dbu_m) ||
        a != ',' || b != ',' || c != ',' || !(input >> std::ws).eof()) {
        std::cerr << "invalid STEP scales: expected L,t_min,h_min,dbu_m in metres\n";
        return CliExit::usage;
    }
    const auto tolerances = compute_tolerances(context, {});
    if (!tolerances || tolerances.value().tau_A < tolerances.value().eps_weld ||
        options.accept_b_tier || !options.material_map.empty()) {
        std::cerr << "invalid STEP measurement options or unsupported acceptance/material map\n";
        return CliExit::usage;
    }
    try {
        const auto imported = import_step(options.input, {tolerances.value(), context.h_xy});
        auto tool = XCAFDoc_DocumentTool::ShapeTool(imported.source->document->Main());
        TDF_LabelSequence roots;
        tool->GetFreeShapes(roots);
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::setprecision(17)
            << "{\"schema\":\"step-boxes/0\",\"units\":\"m\",\"occt_version\":"
            << quote(OCC_VERSION_COMPLETE) << ",\"bbox_tolerance_expansion\":false,\"scales_m\":["
            << context.L << ',' << context.t_min << ',' << context.h_xy << ',' << context.dbu_m
            << "],\"bodies\":[";
        std::vector<std::string> measured_names;
        std::set<std::string> unique_names;
        std::function<void(TDF_Label, std::string, TopLoc_Location)> visit;
        visit = [&](TDF_Label label, std::string prefix, TopLoc_Location parent) {
            const auto path = prefix.empty() ? name(label) : prefix + '/' + name(label);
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
                return;
            }
            if (!unique_names.insert(path).second)
                throw std::runtime_error("duplicate body name " + path);
            const auto shape = tool->GetShape(definition).Moved(location);
            Bnd_Box box;
            BRepBndLib::AddOptimal(shape, box, false, false);
            if (box.IsVoid() || box.IsOpen())
                throw std::runtime_error("unbounded body " + path);
            std::array<double, 6> bounds{};
            box.Get(bounds[0], bounds[1], bounds[2], bounds[3], bounds[4], bounds[5]);
            GProp_GProps properties;
            BRepGProp::VolumeProperties(shape, properties);
            const auto volume = std::abs(properties.Mass());
            if (!std::isfinite(volume) || volume <= 0 ||
                !std::all_of(
                    bounds.begin(), bounds.end(), [](double v) { return std::isfinite(v); }))
                throw std::runtime_error("invalid body measurement " + path);
            if (!measured_names.empty())
                out << ',';
            measured_names.push_back(path);
            out << "{\"name\":" << quote(path) << ",\"bbox_m\":[";
            for (std::size_t i = 0; i < bounds.size(); ++i)
                out << (i ? "," : "") << bounds[i];
            out << "],\"volume_m3\":" << volume << '}';
        };
        for (int i = 1; i <= roots.Length(); ++i)
            visit(roots(i), "", TopLoc_Location());
        if (measured_names != imported.body_names || measured_names.empty())
            throw std::runtime_error("body enumeration does not match production reader");
        out << "],\"defects\":[";
        int result = CliExit::success;
        bool first = true;
        for (const auto& defect : imported.defects) {
            if (!first)
                out << ',';
            first = false;
            const char* tier = defect.tier == Tier::C   ? "C"
                               : defect.tier == Tier::B ? "B"
                               : defect.tier == Tier::A ? "A"
                                                        : "Weld";
            if (defect.tier == Tier::C)
                result = CliExit::import_rejected;
            else if (defect.tier == Tier::B && result == CliExit::success)
                result = CliExit::import_confirmation_required;
            out << "{\"id\":" << quote(defect.defect_id) << ",\"tier\":" << quote(tier)
                << ",\"kind\":" << static_cast<unsigned>(defect.kind)
                << ",\"body\":" << quote(defect.body_name) << ",\"status\":" << quote(defect.status)
                << '}';
        }
        out << "],\"import_exit\":" << result << "}\n";
        std::filesystem::create_directories(import_report_directory(options.output));
        std::ofstream output(options.output);
        output << out.str();
        output.close();
        if (!output)
            throw std::runtime_error("cannot write STEP measurements");
        return result;
    } catch (const Standard_Failure& error) {
        std::cerr << "IMPORT_REJECTED: " << error.GetMessageString() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "IMPORT_REJECTED: " << error.what() << '\n';
    }
    return CliExit::import_rejected;
#endif
}

std::string step_help() {
    return {};
}
} // namespace chipcae::importer
