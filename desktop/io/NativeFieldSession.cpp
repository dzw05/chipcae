#include "NativeFieldSession.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
namespace chipcae::desktop {
namespace {
QString readingCell(const spike::NativeField& field, std::size_t cell) {
    auto xyz = field.center(cell);
    std::ostringstream out;
    out << std::setprecision(17) << "cell " << cell << " = " << field.temperatures[cell] << " K @ ("
        << xyz[0] << ", " << xyz[1] << ", " << xyz[2] << ")";
    return QString::fromStdString(out.str());
}
} // namespace
bool NativeFieldSession::open(const QString& path, const QByteArray& expectedSha) {
    error.clear();
    try {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            throw std::runtime_error("cannot open field");
        if (file.size() > 512LL * 1024 * 1024)
            throw std::runtime_error("field too large");
        auto bytes = file.readAll();
        auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        sha = QString::fromLatin1(hash);
        if (!expectedSha.isEmpty() && expectedSha != hash)
            throw std::runtime_error("sha256 mismatch");
        field =
            spike::decode_native(std::string_view(bytes.constData(), std::size_t(bytes.size())));
        return true;
    } catch (const std::exception& e) {
        error = QString::fromUtf8(e.what());
        field = {};
        return false;
    }
}
QString NativeFieldSession::reading(const std::array<double, 3>& point) const {
    for (std::size_t d = 0; d < 3; ++d) {
        if (!std::isfinite(point[d]))
            return QStringLiteral("缺失：非有限坐标");
        const auto& axis = field.axes[d];
        if (point[d] < axis.front() || point[d] > axis.back())
            return QStringLiteral("缺失：域外");
        if (std::binary_search(axis.begin(), axis.end(), point[d]))
            return QStringLiteral("缺失：格面上的点");
    }
    auto cell = field.locate(point);
    return cell ? readingCell(field, *cell) : QStringLiteral("缺失：没有严格内点单元");
}
QString NativeFieldSession::peakReading() const {
    return readingCell(field, field.peak());
}
} // namespace chipcae::desktop
