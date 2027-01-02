#include "ipc_orientation.hpp"
#ifdef CHIPCAE_ENABLE_ECAD
namespace chipcae::importer {
IpcOrientation decide_ipc_orientation(const std::vector<std::string>& layer_names,
                                      const geometry::ecad::EcadModel& model,
                                      const std::string& board_id,
                                      const std::filesystem::path& board_path) {
    IpcOrientation result;
    std::vector<std::string> sides;
    sides.reserve(layer_names.size());
    for (const auto& name : layer_names) {
        std::string side;
        bool found = false, ambiguous = false;
        for (const auto& source : model.layers)
            if (source.name == name) {
                ambiguous = ambiguous || (found && source.side != side);
                side = source.side;
                found = true;
            }
        sides.push_back(ambiguous ? std::string("AMBIGUOUS") : side);
    }
    auto context = [&](const std::string& reason) {
        std::string text = "board orientation: " + reason + " (board " +
                           (board_id.empty() ? std::string("<unnamed>") : board_id) + ", file " +
                           board_path.string() + ", layers";
        if (layer_names.empty())
            text += " <none>";
        for (std::size_t i = 0; i < layer_names.size(); ++i)
            text += " " + layer_names[i] + "=" + (sides[i].empty() ? "<missing>" : sides[i]);
        return text + ")";
    };
    auto reject = [&](const std::string& reason) {
        result.reject = context(reason);
        return result;
    };
    bool directed = false;
    for (const auto& side : sides) {
        if (side == "AMBIGUOUS")
            return reject("layer name maps to conflicting Layer/@side definitions");
        if (!side.empty() && side != "TOP" && side != "BOTTOM" && side != "INTERNAL")
            return reject("unsupported Layer/@side value '" + side + "'");
        directed = directed || side == "TOP" || side == "BOTTOM";
    }
    if (!directed) {
        // Machine-readable marker: fixed code plus board and layer identifiers only (no file
        // path), so the text does not depend on the run directory.
        std::string layers;
        for (std::size_t i = 0; i < layer_names.size(); ++i)
            layers += (i ? "," : "") + layer_names[i] + ":" +
                      (sides[i].empty() ? std::string("MISSING") : sides[i]);
        result.unverified = "ORIENTATION_UNVERIFIED: code=NO_SIDE_MARKS board=" +
                            (board_id.empty() ? std::string("<unnamed>") : board_id) +
                            " layers=" + layers +
                            "; source order kept, not valid for formal (RB1) acceptance";
        return result;
    }
    // Outer marks must form one run of the first side followed by one run of the other.
    std::string previous;
    int changes = 0;
    for (const auto& side : sides)
        if (side == "TOP" || side == "BOTTOM") {
            changes += !previous.empty() && side != previous;
            previous = side;
        }
    if (changes > 1)
        return reject("outer-side marks switch back after reaching the opposite side");
    if (layer_names.size() < 2)
        return reject("a single stack layer cannot identify two outer sides");
    const auto& first = sides.front();
    const auto& last = sides.back();
    if (first == last && (first == "TOP" || first == "BOTTOM"))
        return reject("both end layers are marked " + first);
    if ((first != "TOP" && first != "BOTTOM") || (last != "TOP" && last != "BOTTOM"))
        return reject("end layers must be marked TOP and BOTTOM");
    result.reverse = first == "TOP";
    return result;
}
} // namespace chipcae::importer
#endif
