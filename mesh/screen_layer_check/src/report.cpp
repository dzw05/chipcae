#include <chipcae/mesh/screen_layer_check/check.hpp>
namespace chipcae::mesh::screen_layer_check {
ObjectV1 report(const std::string& id, const ResultV1& result) {
    ObjectV1 item;
    item["case_id"] = id;
    item["expected"] = ObjectV1::null();
    item["execution_status"] = result.rejected ? "REJECTED" : "SUCCESS";
    item["actual"] = result.actual;
    item["status"] = "UNVERIFIED";
    item["missing_reason"] = result.rejected ? ObjectV1(result.diagnostic)
                                             : ObjectV1("independent oracle comparison required");
    ObjectV1 r;
    r["implementation"] = ObjectV1::array();
    r["implementation"].push_back(item);
    auto& e = r["engineering"];
    e["status"] = "UNVERIFIED";
    e["eligible"] = false;
    e["retain_baseline"] = true;
    e["missing_reason"] = "real integration, independent method signatures and checker-lock limits "
                          "unavailable; owner Zhiwei; I25@3.2";
    r["object_version"] = "offline-layer-check/1";
    r["production_method_version"] = ObjectV1::null();
    r["production_capability_version"] = ObjectV1::null();
    return r;
}
} // namespace chipcae::mesh::screen_layer_check
