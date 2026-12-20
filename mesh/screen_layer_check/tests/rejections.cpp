#include <chipcae/mesh/screen_layer_check/check.hpp>
#include <iostream>
#include <stdexcept>

using namespace chipcae::mesh::screen_layer_check;

void rejected(const ResultV1& result) {
    if (!result.rejected || !result.actual.contains("error_object") ||
        !result.actual.at("error_object").is_string() ||
        result.actual.at("error_object").as<std::string>().empty() || result.diagnostic.empty())
        throw std::runtime_error("expected structured rejection");
}

int main() {
    try {
        const auto interfaces = ObjectV1::parse(R"({
            "reference_K":300,"left_K":310,"right_K":300,"k_left":1,"k_right":1,
            "z":[0,1,2],"left_layer":0,"right_layer":1,"parent":[0,1,0,1],
            "left":[[0,1,0,1]],"right":[[0,1,0,1]],"cell_id":[1],"right_cell_id":[2]
        })");
        if (check_interfaces(interfaces).rejected)
            throw std::runtime_error("valid interfaces rejected");
        {
            auto data = interfaces;
            data["k_left"] = 1e308;
            rejected(check_interfaces(data));
        }
        rejected(execute(ObjectV1::parse(R"({"schema":"layer-check-test/1",
            "operation":"series","data":{"shape":[1,1,1],"cv_dof":[0],
            "k":[],"temperatures":[300]}})")));
        const auto sample = ObjectV1::parse(R"({"operation":"compare","data":{
            "points":[[0,0,0]],"baseline_K":[300],"candidate_K":[300],
            "material_side":["a"],"read_method":["analytic/1"],
            "baseline_cell_id":[0],"candidate_cell_id":[1]}})");
        for (const auto* value : {"[]", "[0,0]", "[0,0,0,0]", "[0,{},0]"}) {
            auto request = sample;
            request["data"]["points"][0] = ObjectV1::parse(value);
            rejected(compare(request));
        }
        for (const auto* key : {"material_side", "read_method"}) {
            auto request = sample;
            request["data"][key][0] = ObjectV1();
            rejected(compare(request));
            request["data"][key][0] = "";
            rejected(compare(request));
        }
        {
            auto request = sample;
            request["data"]["read_method"][0] = "Analytic/1";
            rejected(compare(request));
        }
        for (const auto* key : {"left_layer", "right_layer"}) {
            for (double value : {-1., 1.5, 1e100}) {
                auto data = interfaces;
                data[key] = value;
                rejected(check_interfaces(data));
            }
        }
        for (const auto* side : {"left", "right"}) {
            auto data = interfaces;
            data[side].push_back(ObjectV1::parse("[1,0,1,0]"));
            data[std::string(side) == "left" ? "cell_id" : "right_cell_id"].push_back(3);
            rejected(check_interfaces(data));
        }
        {
            auto data = interfaces;
            data["parent"] = ObjectV1::parse("[1,0,1,0]");
            rejected(check_interfaces(data));
        }
        for (const auto* side : {"parent", "left", "right"}) {
            auto data = interfaces;
            const auto tiny = ObjectV1::parse("[0,1e-200,0,1e-200]");
            if (std::string(side) == "parent") {
                data["parent"] = tiny;
                data["left"][0] = tiny;
                data["right"][0] = tiny;
            } else {
                data[side] =
                    ObjectV1::parse("[[0,1e-200,0,1e-200],[1e-200,1,0,1e-200],[0,1,1e-200,1]]");
                data[std::string(side) == "left" ? "cell_id" : "right_cell_id"] =
                    ObjectV1::parse("[1,3,4]");
            }
            rejected(check_interfaces(data));
        }
        {
            auto data = interfaces;
            data["left"] = ObjectV1::parse("[[0,1e-200,0,1],[1e-200,1,0,1]]");
            data["right"] = ObjectV1::parse("[[0,1,0,1e-200],[0,1,1e-200,1]]");
            data["cell_id"] = ObjectV1::parse("[1,3]");
            data["right_cell_id"] = ObjectV1::parse("[2,4]");
            rejected(check_interfaces(data));
        }
        for (const auto& member : interfaces.object_range()) {
            auto data = interfaces;
            data.erase(member.key());
            rejected(check_interfaces(data));
            ObjectV1 request;
            request["schema"] = "layer-check-test/1";
            request["operation"] = "interfaces";
            request["data"] = data;
            rejected(execute(request));
            data = interfaces;
            data[member.key()] = ObjectV1();
            rejected(check_interfaces(data));
        }
        for (
            const auto* payload :
            {R"({"operation":"compare","data":{}})",
             R"({"operation":"compare","data":{"points":[[0,0,0]],"baseline_K":[],"candidate_K":[],"material_side":[],"read_method":[],"baseline_cell_id":[],"candidate_cell_id":[]}})",
             R"({"operation":"roundtrip","data":{}})",
             R"({"operation":"roundtrip","data":{"values":[{}]}})",
             R"({"operation":"engineering","data":{}})",
             R"({"operation":"engineering","data":{"evidence":{}}})",
             R"({"operation":"cost","data":{}})",
             R"({"operation":"cost","data":{"baseline":{},"candidate":{}}})",
             R"({"operation":"cost","data":{"baseline":{"stages":{"import":{}}},"candidate":{"stages":{"import":1}}}})",
             R"({})"}) {
            auto request = ObjectV1::parse(payload);
            rejected(compare(request));
            if (request.contains("operation")) {
                request["schema"] = "layer-check-test/1";
                rejected(execute(request));
            }
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
