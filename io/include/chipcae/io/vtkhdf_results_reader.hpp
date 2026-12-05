#pragma once

#include "chipcae/io/vtkhdf_results.hpp"

namespace chipcae::io {
class ResultsReader {
public:
    explicit ResultsReader(std::filesystem::path step_file);
    std::vector<std::string> field_names() const;
    ResultsPartition read_hex(const std::vector<std::string>& fields) const;

private:
    std::filesystem::path step_file_;
};
} // namespace chipcae::io
