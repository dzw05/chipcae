#pragma once
#include <chipcae/geometry/ecad/ipc2581.hpp>
#include <string>
#include <vector>

namespace chipcae::material::screen_connections {
// Internal production seam. Records retain model via order (unique id); contacts
// retain stack order. A missing/ambiguous source or unsupported shape rejects the
// assessment. Areas are SI square metres, computed against the copper union.
struct LayerContact {
    std::size_t layer = 0;
    double area_m2 = 0;
};
struct ViaContact {
    std::string id, source;
    std::size_t first = 0, last = 0;
    double conductor_area_m2 = 0, length_m = 0;
    std::vector<LayerContact> contacts;
    bool closed = false;
};
struct ContactAssessment {
    std::vector<ViaContact> vias;
    std::string error;
    bool accepted = false;
};
ContactAssessment assess_contacts(const geometry::ecad::EcadModel& model);
} // namespace chipcae::material::screen_connections
