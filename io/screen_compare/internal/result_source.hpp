#pragma once
#include "types.hpp"
namespace chipcae::screen_compare::internal {
// B must implement this boundary with immutable published objects. No dispatch API.
class ResultSource {
public:
    virtual ~ResultSource() = default;
    virtual const Json& snapshot() const = 0;
    virtual Json resolve(std::string_view result_id, std::string_view side) const = 0;
};
// Caller retains source, immutable snapshot, resolved views and attachments until
// comparison and storage complete. Async callers must capture shared ownership.
Value run_request(const Value& request, const ResultSource& source);
class SyntheticSource final : public ResultSource {
    const Json& source_;
    std::filesystem::path workspace_;

public:
    SyntheticSource(const Json& source, std::filesystem::path workspace)
        : source_(source), workspace_(std::move(workspace)) {}
    const Json& snapshot() const override { return source_; }
    Json resolve(std::string_view result_id, std::string_view side) const override;
};
Json compare(const Json& request, const ResultSource& source);
Json store_comparison(const Json& request,
                      const ResultSource& source,
                      const std::filesystem::path& output);
} // namespace chipcae::screen_compare::internal
