#pragma once
#include <QJsonObject>
#include <string_view>
namespace spike {
// 只读：调用方提供已绑定到比较两侧结果的不可变 field 字节。
// 返回桌面本地证据，不修改 comparison/1 或签发可比性资格。
QJsonObject classify_fields(std::string_view left, std::string_view right);
} // namespace spike
