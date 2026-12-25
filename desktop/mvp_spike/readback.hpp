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
} // namespace spike
