#pragma once
#include "protocol.hpp"

#include <filesystem>
namespace chipcae::screen {
class History {
public:
    void reopen(const std::filesystem::path& path);
    Json list() const;
    Json summary(std::string_view native_id) const;

private:
    Json manifest_ = Json::object();
};
} // namespace chipcae::screen
