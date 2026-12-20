#pragma once
#include <filesystem>
#include <functional>
#include <jsoncons/json.hpp>
#include <string>
#include <string_view>
namespace chipcae::screen_sources::v1 {
using Object = jsoncons::json;
using Rules = std::function<std::string(std::string_view)>;
// Internal, versioned adapter. State commits only after complete validation.
class Session {
public:
    explicit Session(std::filesystem::path directory, Rules rules = {});
    Object apply(const Object& request);
    std::string state_bytes() const;
    std::string snapshot_bytes() const;

private:
    std::filesystem::path directory_;
    Rules rules_;
    Object map_;
    Object snapshot_;
};
#ifdef SCREEN_SOURCES_HAVE_N1
Rules linked_power_rules();
#endif
std::string digest(std::string_view bytes);
Object failure(std::string code, std::string field, std::string reason);
Object reconcile(Object& map, const Object& request);
Object persist(Object& map, const Object& request, const std::filesystem::path& directory);
Object adapt_ecad(const Object& request);
Object snapshot(Object& state, const Object& request, const Rules& rules);
std::string canonical(const Object& value);
} // namespace chipcae::screen_sources::v1
