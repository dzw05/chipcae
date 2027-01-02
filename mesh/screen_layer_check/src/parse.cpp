#include <chipcae/mesh/screen_layer_check/check.hpp>
#include <jsoncons/json_cursor.hpp>
#include <set>
#include <stdexcept>
#include <vector>
namespace chipcae::mesh::screen_layer_check {
ObjectV1 parse_request(const std::string& bytes) {
    jsoncons::json_string_cursor cursor(bytes);
    std::vector<std::set<std::string>> keys;
    for (; !cursor.done(); cursor.next()) {
        const auto& event = cursor.current();
        if (event.event_type() == jsoncons::staj_event_type::begin_object)
            keys.emplace_back();
        else if (event.event_type() == jsoncons::staj_event_type::end_object)
            keys.pop_back();
        else if (event.event_type() == jsoncons::staj_event_type::key) {
            auto key = event.get<std::string>();
            if (keys.empty() || !keys.back().insert(key).second)
                throw std::runtime_error(key);
        }
    }
    return ObjectV1::parse(bytes);
}
} // namespace chipcae::mesh::screen_layer_check
