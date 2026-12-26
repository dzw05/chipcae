#pragma once
#include <QJsonObject>
#include <QString>
namespace chipcae::desktop::editor_v1::identity {
inline bool create(const QString&, const QJsonObject&, const QString&) {
    return false;
}
inline QJsonObject read(const QString&, const QJsonObject&, const QString&) {
    return {};
}
} // namespace chipcae::desktop::editor_v1::identity
