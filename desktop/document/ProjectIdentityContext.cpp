#include "ProjectIdentityContext.hpp"

#include "../identity/src/identity.hpp"

#include <QJsonDocument>
#include <QJsonParseError>
#include <exception>
#include <stdexcept>
#include <vector>

namespace chipcae::desktop {
bool ProjectIdentityContext::open(const QString& projectDirectory) {
    directory_ = projectDirectory;
    return read();
}
bool ProjectIdentityContext::show(const QString& task, const QString& design) {
    return read(task, design);
}
bool ProjectIdentityContext::read(const QString& task, const QString& design) {
    ready_ = false;
    snapshot_ = {};
    error_.clear();
    try {
        std::vector<std::string> args{"show", directory_.toStdString()};
        if (!task.isEmpty() || !design.isEmpty()) {
            args.push_back(task.toStdString());
            args.push_back(design.toStdString());
        }
        const auto bytes = identity::run(args);
        QJsonParseError parse;
        const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(bytes), &parse);
        if (parse.error != QJsonParseError::NoError || !doc.isObject())
            throw std::runtime_error("invalid project identity response");
        snapshot_ = doc.object();
        ready_ = true;
        return true;
    } catch (const std::exception& error) {
        error_ = QString::fromUtf8(error.what());
        return false;
    }
}
} // namespace chipcae::desktop
