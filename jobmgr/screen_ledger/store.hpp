#pragma once
#include "protocol.hpp"

#include <filesystem>
#include <functional>
namespace chipcae::screen {
using FaultHook = std::function<void(std::string_view, std::string_view)>;
class Store {
public:
    explicit Store(std::filesystem::path root, FaultHook fault = {});
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    Json reopen() const;
    void commit(const Json& state, std::string_view boundary);
    void install(std::string_view relative, std::string_view bytes, std::string_view boundary);
    std::string read(std::string_view relative) const;
    const std::filesystem::path& root() const { return root_; }

private:
    std::filesystem::path root_;
    int lock_ = -1;
    bool uncertain_ = false;
    FaultHook fault_;
    void point(std::string_view boundary, std::string_view operation) const;
};
} // namespace chipcae::screen
