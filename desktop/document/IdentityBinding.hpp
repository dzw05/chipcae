#pragma once
#include "../screen_revision_editor/include/screen_revision_editor/editor_v1.hpp"

#include <memory>

namespace chipcae::desktop {
// Private desktop adapter. Callers supply explicit selections; never allocates identity.
class IdentityBinding {
public:
    struct Snapshot {
        QString directory, source;
        QJsonObject identity;
        int generation;
    };
    struct Current {
        int generation;
        QJsonValue parent;
    };
    static std::shared_ptr<const Snapshot>
    read(const QString&, const QString&, const QString&, const QString&, int);
    using Sink = std::function<void(const QJsonObject&, const QJsonObject&)>;
    static editor_v1::PortsV1
        ports(std::shared_ptr<const Snapshot>, std::function<Current()>, Sink, Sink);
};
} // namespace chipcae::desktop
