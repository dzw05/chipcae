#pragma once
#include "../mvp_spike/bc6.hpp"

#include <QString>
namespace chipcae::desktop {
class NativeFieldSession {
public:
    bool open(const QString& path, const QByteArray& expectedSha = {});
    spike::NativeField field;
    QString error, sha;
    QString reading(const std::array<double, 3>& point) const;
    QString peakReading() const;
};
} // namespace chipcae::desktop
