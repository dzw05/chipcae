#include <chipcae/mesh/screen_layer_check/check.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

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
        rejected(validate(ObjectV1::parse(R"({"shape":[1,1,1],"cv_dof":[0],"area":-1})")));
        // Mixed shape/cv_dof requests must not short-circuit to SUCCESS (rulings/pr565.md:21 item
        // 1).
        for (const char* extra :
             {R"("gradient":[1,2])", R"("tensor_diag":[-1,0,0])", R"("cells":[])", R"("bogus":1)"})
            rejected(validate(
                ObjectV1::parse(std::string(R"({"shape":[1,1,1],"cv_dof":[0],)") + extra + "}")));
        {
            const auto pure = validate(
                ObjectV1::parse(R"({"shape":[1,1,1],"cv_dof":[0],"read_method":"analytic/1"})"));
            if (pure.rejected)
                throw std::runtime_error("pure shape/cv_dof contract must still validate");
        }
        {
            auto data = interfaces;
            data["left_K"] = 304;
            data["right_K"] = 312;
            for (bool reverse : {false, true}) {
                data["k_left"] = reverse ? 1. : 1e18;
                data["k_right"] = reverse ? 1e18 : 1.;
                const auto result = check_interfaces(data);
                if (result.rejected ||
                    std::abs(result.actual.at("left_W")[0].as<double>() + 16) > 1e-12 ||
                    std::abs(result.actual.at("right_W")[0].as<double>() - 16) > 1e-12 ||
                    std::abs(result.actual.at("global_balance_W").as<double>()) > 1e-12)
                    throw std::runtime_error("high contrast interface lost conservation");
            }
        }
        {
            auto data = interfaces;
            data["right"] = ObjectV1::parse("[[0,0.5,0,1],[0.5,1,0,1]]");
            data["right_cell_id"] = ObjectV1::parse("[2,3]");
            data["k_left"] = .75;
            data["k_right"] = .75;
            data["left_K"] = 1.6e308;
            data["right_K"] = -1.6e308;
            const auto overflow = check_interfaces(data);
            rejected(overflow);
            if (overflow.actual.at("error_object").as<std::string>() != "interface_flux")
                throw std::runtime_error("row overflow lacks flux diagnostic");
            // The same contributions are individually finite in separate rows.
            data["left"] = data.at("right");
            data["cell_id"] = ObjectV1::parse("[1,4]");
            const auto separate = check_interfaces(data);
            if (separate.rejected)
                throw std::runtime_error("finite subface flux rejected");
            for (std::size_t i = 0; i < 2; ++i) {
                const double left = separate.actual.at("left_W")[i].as<double>();
                const double right = separate.actual.at("right_W")[i].as<double>();
                if (!std::isfinite(left) || left <= 0 || !std::isfinite(right) ||
                    std::abs(left + right) > 1e-12)
                    throw std::runtime_error("individual subface flux lost conservation");
            }
        }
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
        const auto series = ObjectV1::parse(R"({"schema":"layer-check-test/1",
            "operation":"series","data":{"z":[0,1,2],"material":["a","b"],
            "cell_id":[0,1],"k":[1,1],"area":1,"reference_K":300,
            "temperatures":[304,302,300]}})");
        {
            auto request = series;
            request["data"]["raw_json"] = series.at("data").to_string();
            rejected(execute(request));
            request["data"]["k"] = ObjectV1::array();
            request["data"]["temperatures"] = ObjectV1::parse("[300]");
            rejected(execute(request));
            rejected(validate(request.at("data")));
            ObjectV1 standalone;
            standalone["raw_json"] = series.at("data").to_string();
            if (validate(standalone).rejected)
                throw std::runtime_error("standalone validation rejected");
        }
        for (const auto* changes : {R"({"k":[1e308,1e308],"area":1e308})",
                                    R"({"k":[1e-308,1e-308],"area":1e-308})",
                                    R"({"k":[1e-308,1e-308],"z":[0,1,3]})",
                                    R"({"k":[1e308,1e308],"temperatures":[304,302,300]})",
                                    R"({"temperatures":[1e308,-1e308,1e308]})"}) {
            auto request = series;
            const auto data = ObjectV1::parse(changes);
            for (const auto& member : data.object_range())
                request["data"][member.key()] = member.value();
            rejected(execute(request));
        }
        {
            auto data = series.at("data");
            data["shape"] = ObjectV1::parse("[1,1,1]");
            data["cv_dof"] = ObjectV1::parse("[0]");
            if (validate(data).rejected)
                throw std::runtime_error("valid mixed layer contract rejected");
            data["area"] = -1;
            rejected(validate(data));
        }
        for (const auto* temperatures : {"[300,300,300]", "[300,302,304]"}) {
            auto request = series;
            request["data"]["temperatures"] = ObjectV1::parse(temperatures);
            if (execute(request).rejected)
                throw std::runtime_error("valid zero or reverse flow rejected");
        }
        const auto sample = ObjectV1::parse(R"({"operation":"compare","data":{
            "points":[[0,0,0]],"baseline_K":[300],"candidate_K":[300],
            "material_side":["a"],"read_method":["analytic/1"],
            "baseline_cell_id":[0],"candidate_cell_id":[1]}})");
        for (const auto* point : {"[0.0,0.0,0.0]", "[-0.0,0,0]"}) {
            auto request = sample;
            for (const auto* key : {"baseline_K",
                                    "candidate_K",
                                    "material_side",
                                    "read_method",
                                    "baseline_cell_id",
                                    "candidate_cell_id"})
                request["data"][key].push_back(sample.at("data").at(key)[0]);
            request["data"]["points"].push_back(ObjectV1::parse(point));
            rejected(compare(request));
            request["data"]["material_side"][1] = "b";
            if (compare(request).rejected)
                throw std::runtime_error("distinct material side rejected");
        }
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
