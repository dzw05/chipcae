#include "chipcae/io/vtkhdf_results_reader.hpp"

namespace chipcae::io {
// TEST-FIRST stubs: provide linkage only. The acceptance assertions must fail until implemented.
ResultsReader::ResultsReader(std::filesystem::path) {}

std::vector<std::string> ResultsReader::field_names() const {
    return {};
}

ResultsPartition ResultsReader::read_hex(const std::vector<std::string>&) const {
    return {};
}
} // namespace chipcae::io
