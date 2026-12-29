#pragma once
// Shared IPC-2581 board orientation decision for the single-board and assembly imports.
// IPC-2581 lists the stackup from one outer side to the other, while the numeric stack grows
// from z = 0 upward and AttachSide::top means the +z face. The decision uses the source
// Layer/@side of the layers that actually enter the numeric stack.
#ifdef CHIPCAE_ENABLE_ECAD
#include "chipcae/geometry/ecad/ipc2581.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace chipcae::importer {
struct IpcOrientation {
    std::string reject;     // Non-empty: the source orientation cannot be used (reason text).
    std::string unverified; // Non-empty: no TOP/BOTTOM mark; source order kept (marker text).
    bool reverse = false;   // Layers listed TOP first: reverse to bottom-up.
};
// layer_names: numeric stack layers in source order. Boards without any TOP/BOTTOM mark keep
// the legacy order; their orientation is UNVERIFIED and .unverified carries the marker text.
IpcOrientation decide_ipc_orientation(const std::vector<std::string>& layer_names,
                                      const geometry::ecad::EcadModel& model,
                                      const std::string& board_id,
                                      const std::filesystem::path& board_path);
} // namespace chipcae::importer
#endif
