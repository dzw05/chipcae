#pragma once
#include <QJsonObject>
#include <QString>
#include <string_view>
namespace spike {
// Caller supplies independently bound design identities and display geometry.
// Geometry must bind the exact die ID set once each; array positions do not bind identities.
// readbackDies follows the validated comparison order and preserves numeric/null evidence.
// oldPoint/newPeak are per-die display lines; attributed nulls never use peak/cache values.
QJsonObject readback(std::string_view bytes,
                     const QString& leftDesign,
                     const QString& rightDesign,
                     const QJsonObject& geometry);
// 隔离读回入口：field 字节须由调用方绑定到 comparison 两侧的不可变结果。
QJsonObject readback(std::string_view bytes,
                     const QString& leftDesign,
                     const QString& rightDesign,
                     const QJsonObject& geometry,
                     std::string_view leftField,
                     std::string_view rightField);
} // namespace spike
