#pragma once
#include "types.hpp"

#include <functional>
#include <string_view>
namespace chipcae::io::screen_receipt {
Json verify_method(const std::string& method, const std::string& capability, const Json& originals);
Json write_receipt(const std::filesystem::path&,
                   const Json& input,
                   const Json& geometry,
                   const Json& model,
                   const Json& context,
                   std::function<void(std::string_view)> checkpoint = {});
Json read_receipt(const std::filesystem::path&, const Json& input, const Json& context);
Json parse_json(std::string_view bytes, const Limits& limits = {});
std::string canonical(const Json& value);
std::string typed_hash(std::string_view kind, Json payload);
std::string byte_hash(std::string_view bytes);
std::size_t block_size(const BlockHeader& header, const Limits& limits = {});
Json numerical_gate(std::string_view gate,
                    double value,
                    bool evidence,
                    std::span<const double> applicable = {});
Json search_dies(const Json& input, const Json& cells);
Json merge_probes(const Json& probes, const Json& cells);
Json inspect_sources(const Json& input, const Json& cells, const Json& rows);
Json material_cv_ids(const Json& input, const Json& cells, std::string_view material_id);
Json project_hmm_load(const Json& audit);
Json temperature(
    std::string_view kind, double native, double ambient, const Json& stress_free, double reported);
Json stream_sort(const std::filesystem::path& source,
                 const std::filesystem::path& destination,
                 std::size_t run_records,
                 const Limits& limits = {});
} // namespace chipcae::io::screen_receipt
