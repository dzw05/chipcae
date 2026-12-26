#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace spike {
struct NativeField {
    std::array<std::vector<double>, 3> axes;
    std::vector<double> temperatures;
    QJsonArray dies;
    QJsonObject boundary;
    std::string original;
    std::optional<std::size_t> locate(const std::array<double, 3>& point) const;
    std::size_t peak() const;
    std::array<double, 3> center(std::size_t cell) const;
};
NativeField decode_native(std::string_view bytes);
// 只读：调用方提供已绑定到比较两侧结果的不可变 field 字节。
// 返回桌面本地证据，不修改 comparison/1 或签发可比性资格。
QJsonObject classify_fields(std::string_view left, std::string_view right);
} // namespace spike
