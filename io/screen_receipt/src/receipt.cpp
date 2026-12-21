#include "package.hpp"

#include <chrono>
#include <fstream>
#include <sys/resource.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif
namespace chipcae::io::screen_receipt {
namespace {
using Clock = std::chrono::steady_clock;
[[noreturn]] void reject(const std::string& id,
                         const std::string& field,
                         const std::string& why,
                         const std::string& code = "INTEGRITY_FAILED") {
    throw CodecError({code, id, field, why});
}
Json subset(const Json& j, std::initializer_list<const char*> names) {
    Json out;
    for (auto name : names)
        out[name] = j.at(name);
    return out;
}
Json common(const Json& binding) {
    return subset(binding,
                  {"attempt_id",
                   "generation",
                   "process_instance",
                   "input_hash",
                   "model_id",
                   "model_hash",
                   "native_version",
                   "selection_mesh_sig",
                   "native_mesh_sig",
                   "preview_sha256",
                   "method",
                   "capability_version",
                   "checker_lock_sha256"});
}
Json cost(Clock::time_point start) {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "process RSS");
    I peak = usage.ru_maxrss, step = 0;
#ifdef __APPLE__
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    require(task_info(mach_task_self(),
                      MACH_TASK_BASIC_INFO,
                      reinterpret_cast<task_info_t>(&info),
                      &count) == KERN_SUCCESS,
            "task RSS");
    step = info.resident_size;
#else
    peak *= 1024;
    std::ifstream stat("/proc/self/statm");
    I pages;
    require(bool(stat >> pages >> step), "statm");
    step *= sysconf(_SC_PAGESIZE);
#endif
    Json stage = Json{jsoncons::json_object_arg,
                      {{"name", "receipt_attachments"},
                       {"wall_s", std::chrono::duration<double>(Clock::now() - start).count()}}};
    return Json{jsoncons::json_object_arg,
                {{"native_calls", 1},
                 {"self_peak_rss_bytes", peak},
                 {"self_step_rss_bytes", step},
                 {"stages", Json(jsoncons::json_array_arg, {stage})}}};
}
void manifest(const fs::path& root, const Json& files) {
    std::set<std::string> seen;
    for (auto& f : files.array_range()) {
        keys(f, {"name", "path", "bytes", "sha256"});
        std::string name = f.at("name").as<std::string>();
        if (!seen.insert(name).second)
            reject(name, "/files", "duplicate logical name");
    }
    for (std::size_t i = 0; i < 3; ++i) {
        std::string name = attachments[i], key = "/files/" + std::to_string(i);
        if (i >= files.size())
            reject(name, "/files", "missing attachment");
        auto& f = files.at(i);
        if (f.at("name") != name)
            reject(f.at("name").as<std::string>(), key + "/name", "unexpected name or order");
        if (f.at("path") != name)
            reject(name, key + "/path", "uncontrolled path");
        try {
            require(f.at("bytes").is_int64() && same_value(file_record(root, name), f),
                    "size or raw digest mismatch");
        } catch (const std::exception& e) {
            reject(name, key, e.what());
        }
    }
    require(files.size() == 3 && std::distance(fs::directory_iterator(root / "artifacts"),
                                               fs::directory_iterator{}) == 3,
            "attachment inventory");
}
void identity(const Json& input, const Json& ctx, const Json& receipt) {
    auto& b = receipt.at("binding");
    std::string attempt = b.at("attempt_id").as<std::string>();
    if (receipt.at("schema") != "screen/1")
        reject(attempt, "/schema", "unknown schema", "UNSUPPORTED");
    auto method = b.at("method");
    if (method != "cc_struct_tpfa/1" && method != "fvm_hmm_face/1")
        reject(attempt, "/binding/method", "unknown method", "UNSUPPORTED");
    if (!receipt.at("model").contains("temperature_kind"))
        reject(b.at("model_id").as<std::string>(),
               "/model/temperature_kind",
               "missing reference",
               "REFERENCE_MISSING");
    auto& command = ctx.contains("submit_without_case") ? ctx.at("submit_without_case") : ctx;
    for (auto key : {"checker_lock_sha256",
                     "method",
                     "source_hash",
                     "input_hash",
                     "physics_hash",
                     "request_id",
                     "capability_version",
                     "project_id",
                     "task_id",
                     "design_id",
                     "preview_sha256"})
        if (b.at(key) != command.at(key))
            reject(attempt, std::string("/binding/") + key, "request binding differs");
    require(b.at("input_hash") == typed_hash("input", input) &&
                b.at("physics_hash") == typed_hash("physics", input),
            "case differs");
    std::set<std::string> ids;
    for (auto& d : receipt.at("dies").array_range())
        if (!ids.insert(d.at("die_id").as<std::string>()).second)
            reject(d.at("die_id").as<std::string>(), "/dies", "duplicate die");
    for (auto& d : input.at("dies").array_range())
        if (!ids.erase(d.at("die_id").as<std::string>()))
            reject(d.at("die_id").as<std::string>(), "/dies", "missing die");
    require(ids.empty(), "unexpected die");
    if (b.at("request_sha256") != (ctx.contains("origin")
                                       ? byte_hash(ctx.at("origin").at("request").as_string_view())
                                       : byte_hash(canonical(command))) ||
        b.at("command_hash") != typed_hash("command", command))
        reject(command.at("request_id").as<std::string>(),
               "/binding/request_sha256",
               "request content changed",
               "REQUEST_CONFLICT");
}
void check_plan(const Json& input, const Json& context) {
    auto& plan = context.at("preview_snapshot");
    auto& selection = plan.at("selection");
    auto& command = context.at("submit_without_case");
    keys(plan, {"context", "selection", "planned_cells"});
    keys(command,
         {"schema",
          "project_id",
          "request_id",
          "op",
          "task_id",
          "design_id",
          "design_parent_id",
          "source_hash",
          "input_hash",
          "physics_hash",
          "budget",
          "probes",
          "purpose",
          "capability_version",
          "method",
          "object_map_version",
          "checker_lock_sha256",
          "preview_sha256"});
    keys(selection.at("axes_m"), {"x", "y", "z"});
    const auto& budget = command.at("budget");
    keys(budget, {"mesh_cells", "total_heat_cells", "heat_solves"});
    for (auto key : {"mesh_cells", "total_heat_cells", "heat_solves"})
        require(budget.at(key).is_int64() && budget.at(key).as<I>() > 0, "invalid budget");
    if (selection.at("method") != "cc_struct_tpfa/1" && selection.at("method") != "fvm_hmm_face/1")
        reject(context.at("origin").at("attempt_id").as<std::string>(),
               "/binding/method",
               "unknown method",
               "UNSUPPORTED");
    require(plan.at("planned_cells").is_int64() &&
                plan.at("planned_cells") <= budget.at("total_heat_cells") &&
                plan.at("planned_cells") <=
                    (selection.at("method") == "cc_struct_tpfa/1" ? 1000000 : 53000) &&
                plan.at("planned_cells").as<I>() > 0 &&
                plan.at("planned_cells") <= command.at("budget").at("mesh_cells"),
            "planned cells or budget");
    auto expected = command;
    for (auto k : {"op", "request_id", "preview_sha256"})
        expected.erase(k);
    require(same_value(plan.at("context"), expected) && command.at("op") == "submit" &&
                command.at("schema") == "screen/1" &&
                command.at("preview_sha256") == typed_hash("preview", plan),
            "preview binding");
    keys(selection,
         {"method",
          "method_version",
          "axes_m",
          "partitions",
          "refinements",
          "selection_constraints",
          "settings"});
    require(command.at("method") == selection.at("method") && selection.at("method_version") == "1",
            "method selection");
    require(command.at("input_hash") == typed_hash("input", input) &&
                command.at("physics_hash") == typed_hash("physics", input),
            "case hash");
    require(input.at("schema") == "chipcae.screen-case/1" && !input.at("dies").empty(),
            "invalid input");
}
Json model_file(
    const Json& input, const Json& plan, Json& binding, const Package& pkg, const Json& version) {
    auto& sel = plan.at("selection");
    require(pkg.cells.size() == plan.at("planned_cells").as<std::size_t>(), "plan cell count");
    auto settings = sel.at("settings");
    Json arrays = Json(jsoncons::json_array_arg), op = Json(jsoncons::json_array_arg),
         exact = Json(jsoncons::json_array_arg);
    for (auto& [p, a] : pkg.data) {
        bool structure = p.starts_with("/struct/") && p != "/struct/mg" && p != "/struct/order" &&
                         !p.starts_with("/struct/mg_arrays/");
        if (p.starts_with("/exact/")) {
            exact.push_back(p.substr(6));
            continue;
        }
        if ((p.starts_with("/VTKHDF/") && !p.ends_with("/T_cell_K")) || structure ||
            std::set<std::string>{"/cv/native_region_id",
                                  "/cv/centroid_m",
                                  "/cv/volume_m3",
                                  "/cv/part_off",
                                  "/cv/part",
                                  "/cv/face_off",
                                  "/cv/face",
                                  "/eq/face",
                                  "/eq/dof",
                                  "/face/lo",
                                  "/face/hi",
                                  "/face/side",
                                  "/face/area_m2",
                                  "/face/centroid_m",
                                  "/face/normal"}
                .contains(p))
            arrays.push_back(a.descriptor(p));
        if (structure || p.starts_with("/struct/mg_arrays/") || p.starts_with("/local/") ||
            p == "/eq/row_off" || p == "/eq/col" || p == "/eq/A_W_K" ||
            p.starts_with("/eq/boundary_"))
            op.push_back(a.descriptor(p));
    }
    settings["exact_paths"] = exact;
    settings["precision"] = std::numeric_limits<long double>::digits;
    settings["rounding"] = "nearest";
    settings["accumulation"] = "face order";
    Json native = subset(sel, {"method", "method_version"});
    native["settings"] = settings;
    native["regions"] = pkg.regions;
    native["arrays"] = arrays;
    Json arithmetic = Json{jsoncons::json_object_arg,
                           {{"method", sel.at("method")}, {"arrays", op}, {"order", pkg.order}}};
    if (!pkg.mg.is_null())
        arithmetic["mg"] = pkg.mg;
    binding["selection_mesh_sig"] = typed_hash("selection-mesh", sel);
    binding["native_mesh_sig"] = typed_hash("native-mesh", native);
    Json def = subset(binding,
                      {"physics_hash",
                       "selection_mesh_sig",
                       "native_mesh_sig",
                       "native_version",
                       "method",
                       "capability_version",
                       "checker_lock_sha256"});
    def.merge_or_update(
        Json{jsoncons::json_object_arg,
             {{"method_version", sel.at("method_version")},
              {"operator_sig", typed_hash("operator", arithmetic)},
              {"settings", settings},
              {"solver_version", version},
              {"material_blocks",
               input.get_value_or<Json>("material_blocks", Json(jsoncons::json_array_arg))},
              {"material_evidence", input.get_value_or<Json>("material_evidence", Json(nullptr))},
              {"projection_version", sel.at("method")},
              {"recovery_version", sel.at("method")},
              {"read_method", "cv-cell/1"},
              {"boundary", input.at("boundary")},
              {"materials", input.at("materials")}}});
    binding["model_hash"] = typed_hash("model", def);
    return Json{jsoncons::json_object_arg,
                {{"schema", "screen-model/1"},
                 {"binding", common(binding)},
                 {"selection", sel},
                 {"native", native},
                 {"definition", def}}};
}
Json report(const Json& input,
            const Json& binding,
            const Package& pkg,
            const Json& model,
            const Json& summary,
            const Json& probes) {
    auto& bc = input.at("boundary");
    double ambient = bc.at("ambient_C").as<double>(), stress = bc.at("stress_free_C").as<double>();
    for (auto key : {"skipped_refinements", "simplifications", "reuse"})
        require(summary.at(key).is_array(), key);
    for (auto key : {"skipped_refinements", "simplifications"})
        for (auto& str : summary.at(key).array_range())
            require(str.is_string() && !str.as_string_view().empty(), key);
    auto m = subset(summary,
                    {"temperature_kind",
                     "ambient_C",
                     "stress_free_C",
                     "datum_K",
                     "skipped_refinements",
                     "simplifications",
                     "reuse"});
    require(m.at("temperature_kind") == "absolute_K" && m.at("ambient_C") == ambient &&
                m.at("stress_free_C") == stress && m.at("datum_K") == ambient - stress,
            "temperature reference");
    for (auto& r : m.at("reuse").array_range())
        keys(r,
             {"object", "dependency_hash", "planned", "actual", "extent", "reuse_from", "reason"});
    m.merge_or_update(subset(binding, {"model_id", "model_hash"}));
    m["definition"] = model.at("definition");
    m["cell_count"] = pkg.cells.size();
    m["dof_count"] = pkg.dofs;
    auto values = search_dies(input, pkg.cells);
    auto& dies = values.at("dies");
    Json metrics = Json(jsoncons::json_array_arg);
    auto requested = input.at("metrics");
    std::sort(requested.array_range().begin(), requested.array_range().end());
    for (auto& d : dies.array_range()) {
        auto& peak = d.at("candidates").at(0);
        auto& c = pkg.cells.at(peak.at("cv_id").as<std::size_t>());
        double watts = 0, total = 0, volume = 0;
        for (auto& row : pkg.loads.at("sources").array_range())
            if (row.at("die_id") == d.at("die_id").as<std::string>()) {
                watts += row.at("input_W").as<double>();
                total += row.at("integrated_power_W").as<double>();
                if (row.at("kind") == "background")
                    volume = row.at("volume_m3").as<double>();
            }
        d.merge_or_update(
            Json{jsoncons::json_object_arg,
                 {{"native_region_id", c.at("native_region_id")},
                  {"material_side", peak.at("material_side")},
                  {"read_method", "cv-cell/1"},
                  {"power_W", watts},
                  {"volume_m3", volume},
                  {"integrated_power_W", total},
                  {"peak_C", peak.at("temperature_C")},
                  {"peak_xyz_um", peak.at("xyz_um")},
                  {"peak_rise_ambient_K", peak.at("temperature_C").as<double>() - ambient},
                  {"mean_rise_ambient_K", d.at("mean_C").as<double>() - ambient},
                  {"risks", Json(jsoncons::json_array_arg)},
                  {"missing", Json(jsoncons::json_array_arg)}}});
        for (auto& metric : requested.array_range())
            metrics.push_back(
                Json{jsoncons::json_object_arg,
                     {{"die_id", d.at("die_id")},
                      {"metric", metric},
                      {"source", "cv-cell/1"},
                      {"position_ambiguous",
                       d.at("candidates").size() > 1 &&
                           d.at("candidates")[1].at("temperature_C") == peak.at("temperature_C")},
                      {"coverage", "all CVs"},
                      {"risks", Json(jsoncons::json_array_arg, {"UNVERIFIED"})},
                      {"missing", Json(jsoncons::json_array_arg)},
                      {"next_action", "independent verification"}}});
    }
    auto checks = pkg.checks;
    Json items = Json(jsoncons::json_array_arg);
    auto record = [&](std::string id, std::string gate, std::string component, double value) {
        auto result = numerical_gate(gate, value, false);
        auto item = subset(binding, {"method", "capability_version", "checker_lock_sha256"});
        item.merge_or_update(
            Json{jsoncons::json_object_arg,
                 {{"check_id", id},
                  {"scope", "package"},
                  {"component", component},
                  {"object_id", binding.at("attempt_id")},
                  {"checker_version", "UNVERIFIED"},
                  {"unit", gate == "residual_relative" ? "1" : "W"},
                  {"value", canonical(value)},
                  {"status", result.at("status")},
                  {"reason",
                   result.at("status") == "FAIL" ? "original limit exceeded"
                                                 : "external signatures unavailable"}}});
        items.push_back(item);
    };
    for (auto side : {"xmax", "xmin", "ymax", "ymin"})
        record("adiabatic_abs", side, side, checks.at("side_W").at(side).as<double>());
    record("global_abs", "global_W", "global", checks.at("global_W").as<double>());
    record("max_cell_abs", "max_cell_abs_W", "cell", checks.at("max_cell_abs_W").as<double>());
    record("original_relative",
           "residual_relative",
           "residual",
           checks.at("residual_relative").as<double>());
    checks["items"] = items;
    Json evidence =
        Json{jsoncons::json_object_arg,
             {{"field_sha256", byte_hash(pkg.data.at("/VTKHDF/CellData/T_cell_K").bytes)},
              {"metrics", metrics}}};
    return Json{jsoncons::json_object_arg,
                {{"schema", "screen/1"},
                 {"binding", binding},
                 {"model", m},
                 {"loads", pkg.loads},
                 {"checks", checks},
                 {"dies", dies},
                 {"probes", merge_probes(probes, pkg.cells).at("probes")},
                 {"evidence", evidence}}};
}
Json request_binding(const Json& input, const Json& ctx) {
    auto& cmd = ctx.at("submit_without_case");
    Json b = subset(cmd,
                    {"schema",
                     "project_id",
                     "task_id",
                     "design_id",
                     "request_id",
                     "input_hash",
                     "physics_hash",
                     "source_hash",
                     "method",
                     "preview_sha256",
                     "capability_version",
                     "checker_lock_sha256"});
    b["command_hash"] = typed_hash("command", cmd);
    auto& origin = ctx.at("origin");
    b.merge_or_update(subset(origin,
                             {"attempt_id",
                              "attempt_no",
                              "generation",
                              "run_id",
                              "process_instance",
                              "pid",
                              "model_id",
                              "native_version",
                              "native_calls"}));
    for (auto name : {"case", "request", "intent", "start", "synced"}) {
        auto bytes = origin.at(name).as_string_view();
        b[std::string(name) + "_sha256"] = byte_hash(bytes);
    }
    require(same_value(parse_json(origin.at("case").as<std::string>()), input) &&
                b.at("native_calls") == 1,
            "input or call count");
    return b;
}
Package replay(const Json& input, const Json& selection, const Tables& data, bool functional) {
    if (selection.at("method") == "cc_struct_tpfa/1")
        return structured(input, selection, data, functional);
    if (selection.at("method") == "fvm_hmm_face/1")
        return hmm(input, selection, data);
    reject("method", "/binding/method", "unknown method", "UNSUPPORTED");
}
Tables samples(const Json& input, const Json& geometry) {
    Tables sample;
    double ref = input.at("boundary").at("ambient_C").as<double>() + 273.15;
    sample.f("/eq/reference_K", ref);
    for (auto& c : geometry.at("cells").array_range())
        sample.f("/eq/x_K", c.at("T_cell_K").as<double>() - ref);
    auto rows = geometry.at("source_rows");
    std::sort(
        rows.array_range().begin(), rows.array_range().end(), [](const Json& a, const Json& b) {
            for (auto key : {"die_id", "spot_id", "cv_id"})
                if (a.at(key) != b.at(key))
                    return a.at(key) < b.at(key);
            return false;
        });
    for (auto& r : rows.array_range())
        sample.f("/source/power_W", r.at("power_W").as<double>());
    return sample;
}
void compare(const Tables& expected, const Tables& data) {
    for (auto& [path, a] : expected)
        require(data.contains(path) && data.at(path) == a, "array differs: " + path);
    require(expected.size() == data.size(), "extra dataset");
}
} // namespace
Tables descriptors(const Json& rows) {
    Tables result;
    for (auto& row : rows.array_range()) {
        std::string path = row.at("path").as<std::string>(),
                    type = row.at("dtype").as<std::string>();
        auto shape = row.at("shape").as<Dims>();
        require(!result.contains(path) && path.starts_with("/") && path.find("..") == path.npos,
                "dataset name");
        if (type == "json") {
            result.json(path, row.at("data"));
            continue;
        }
        auto width = shape.size() == 2 ? shape[1] : 1;
        require(width > 0 && shape.size() <= 2 && !shape.empty(), "shape");
        for (auto& v : row.at("data").array_range()) {
            if (type == "f8")
                result.f(path, v.as<double>(), width);
            else if (type == "i8" && v.is_int64())
                result.i(path, v.as<I>(), width);
            else if (type == "u1" && v.is_int64() && v >= 0 && v < 256)
                result.u(path, v.as<unsigned char>());
            else if (type == "hex")
                result.exact(path.substr(6), std::stold(v.as<std::string>()));
            else
                require(false, "dataset type");
        }
        if (row.at("data").empty())
            result[path] = {type, {0}, {}};
        require(result.at(path).shape == shape && result.at(path).size() % width == 0,
                "dataset length");
    }
    return result;
}
Json write_receipt(const fs::path& root,
                   const Json& input,
                   const Json& geometry,
                   const Json& summary,
                   const Json& context,
                   FaultHook hook) {
    auto start = Clock::now();
    std::string id;
    try {
        if (!context.contains("origin"))
            reject(id, "/binding/origin", "missing originals", "INPUT_INVALID");
        const auto& origin = context.at("origin");
        id = origin.at("attempt_id").as<std::string>();
        Publication tx(root, id, std::move(hook));
        tx.stage_case(input);
        validate_case(input);
        check_plan(input, context);
        auto binding = request_binding(input, context);
        auto& plan = context.at("preview_snapshot");
        auto& selection = plan.at("selection");
        require(same_value(summary.at("selection"), selection), "model selection");
        bool functional = origin.at("native_version") == "synthetic-functional-only";
        bool partial = functional && selection.at("method") == "cc_struct_tpfa/1" &&
                       !geometry.contains("datasets");
        auto supplied = partial ? samples(input, geometry) : descriptors(geometry.at("datasets"));
        auto pkg = replay(input, selection, supplied, functional);
        if (!partial)
            compare(pkg.data, supplied);
        else {
            // The functional source has one background label shared by all layers.
            // Rebuild native regions from the input, checking all other supplied fields.
            for (auto name : {"audit", "field"})
                for (auto& [path, a] : descriptors(geometry.at(name))) {
                    if (path == "/VTKHDF/CellData/native_region_id")
                        continue;
                    require(pkg.data.contains(path) && pkg.data.at(path) == a,
                            "provided array differs: " + path);
                }
            require(geometry.at("cells").size() == pkg.cells.size(), "missing input cell");
            for (std::size_t c = 0; c < pkg.cells.size(); ++c)
                for (auto k : {"cv_id", "die_id", "bounds_m", "xyz_m", "volume_m3", "T_cell_K"})
                    require(geometry.at("cells").at(c).at(k) == pkg.cells.at(c).at(k),
                            std::string("input support differs: ") + k);
        }
        require(
            same_value(input.get_value_or<Json>("material_blocks", Json(jsoncons::json_array_arg)),
                       summary.at("material_blocks")) &&
                same_value(input.get_value_or<Json>("material_evidence", Json(nullptr)),
                           summary.at("material_evidence")),
            "material evidence");
        auto model = model_file(input, plan, binding, pkg, origin.at("solver_version"));
        auto probes = validate_binding(binding, context, origin.at("solver_version"));
        auto receipt = report(input, binding, pkg, model, summary, probes);
        require(fs::create_directory(tx.stage / "artifacts"), "staging");
        tx.put(tx.stage / attachments[2], model.to_string() + "\n");
        for (int i = 0; i < 2; ++i) {
            auto path = tx.stage / attachments[i];
            write_hdf(path, i == 1, model.at("binding"), pkg.data);
            tx.sync_file(path);
        }
        tx.install();
        receipt["files"] = Json(jsoncons::json_array_arg);
        for (auto name : attachments)
            receipt["files"].push_back(file_record(root, name));
        receipt["cost"] = cost(start);
        receipt["result_hash"] = typed_hash("result", receipt);
        tx.finish(receipt);
        return Json{jsoncons::json_object_arg,
                    {{"receipt", receipt}, {"eligible", false}, {"publication_blocked", true}}};
    } catch (const CodecError&) {
        throw;
    } catch (const jsoncons::json_exception& e) {
        reject(id, "/binding", e.what(), "INPUT_INVALID");
    } catch (const std::exception& e) {
        reject(id, "/binding/attempt_id", e.what(), "PERSISTENCE_FAILED");
    }
}
Json read_receipt(const fs::path& attempt, const Json& input, const Json& context) {
    try {
        require(is_directory(symlink_status(attempt)) && !fs::exists(attempt / "failure.json"),
                "invalid attempt");
        Snapshot snapshot(attempt);
        const auto& root = snapshot.path;
        auto receipt = read_document(root / "receipt.json");
        if (!receipt.contains("schema"))
            reject("", "/schema", "missing schema", "INPUT_INVALID");
        if (receipt.at("schema") != "screen/1") {
            auto id = context.contains("origin")
                          ? context.at("origin").at("attempt_id").as<std::string>()
                          : std::string{};
            if (receipt.contains("binding") && receipt.at("binding").contains("attempt_id") &&
                receipt.at("binding").at("attempt_id").is_string())
                id = receipt.at("binding").at("attempt_id").as<std::string>();
            reject(id, "/schema", "expected screen/1", "UNSUPPORTED");
        }
        keys(receipt,
             {"schema",
              "binding",
              "model",
              "loads",
              "checks",
              "dies",
              "probes",
              "evidence",
              "cost",
              "files",
              "result_hash"});
        manifest(root, receipt.at("files"));
        validate_case(input);
        identity(input, context, receipt);
        check_plan(input, context);
        require(same_value(parse_json(context.at("origin").at("case").as<std::string>()), input),
                "authoritative case differs from input");
        require(receipt.at("result_hash") == typed_hash("result", receipt), "result digest");
        auto model = read_document(root / attachments[2]);
        if (model.at("schema") != "screen-model/1")
            reject(attachments[2], "/schema", "expected screen-model/1", "UNSUPPORTED");
        auto binding = receipt.at("binding");
        auto probes =
            validate_binding(binding, context, model.at("definition").at("solver_version"));
        auto& plan = context.at("preview_snapshot");
        require(same_value(model.at("binding"), common(binding)), "model binding");
        Tables data;
        for (int i = 0; i < 2; ++i)
            read_hdf(root / attachments[i], i == 1, model.at("binding"), data);
        auto pkg = replay(input,
                          plan.at("selection"),
                          data,
                          binding.at("native_version") == "synthetic-functional-only");
        compare(pkg.data, data);
        auto rebuilt =
            model_file(input, plan, binding, pkg, model.at("definition").at("solver_version"));
        require(same_value(rebuilt, model), "model definition or signatures");
        auto expected = report(input, binding, pkg, rebuilt, receipt.at("model"), probes);
        auto& fees = receipt.at("cost");
        keys(fees, {"native_calls", "stages", "self_peak_rss_bytes", "self_step_rss_bytes"});
        require(fees.at("native_calls").is_int64() && fees.at("self_peak_rss_bytes").is_int64() &&
                    fees.at("self_step_rss_bytes").is_int64() && fees.at("stages").is_array() &&
                    fees.at("native_calls") == 1 && fees.at("self_peak_rss_bytes").as<I>() > 0 &&
                    fees.at("self_step_rss_bytes").as<I>() > 0 && !fees.at("stages").empty(),
                "cost");
        std::set<std::string> stages;
        for (auto& s : fees.at("stages").array_range()) {
            keys(s, {"name", "wall_s"});
            require(s.at("name").is_string() && !s.at("name").as_string_view().empty() &&
                        stages.insert(s.at("name").as<std::string>()).second &&
                        s.at("wall_s").is_number() && s.at("wall_s").as<double>() >= 0,
                    "stage");
        }
        expected.merge_or_update(subset(receipt, {"cost", "files", "result_hash"}));
        require(same_value(expected, receipt), "receipt replay differs");
        return Json{jsoncons::json_object_arg,
                    {{"receipt", receipt}, {"eligible", false}, {"publication_blocked", true}}};
    } catch (const CodecError&) {
        throw;
    } catch (const std::exception& e) {
        reject(attachments[0], "/files/0", e.what());
    }
}
} // namespace chipcae::io::screen_receipt
