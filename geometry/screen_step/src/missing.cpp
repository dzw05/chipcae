#include "chipcae/screen_step/import_v1.hpp"
namespace chipcae::screen_step {
std::string encode_f8(const std::vector<double>&) {
    return {};
}
std::vector<double> decode_f8(const std::string&) {
    return {};
}
// TEST-FIRST link stubs only. No recognition, validation, or partition behavior exists yet.
ResultV1 recognize_boxes(const ImportRequestV1&) {
    return {"UNVERIFIED", {}, {}, false};
}
ResultV1 resolve_materials(const ImportRequestV1&) {
    return {"UNVERIFIED", {}, {}, false};
}
} // namespace chipcae::screen_step
