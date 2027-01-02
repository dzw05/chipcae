#include "readback.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <iostream>
int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    QFile file(argv[1]);
    if (!file.open(QIODevice::ReadOnly))
        return 2;
    QJsonObject geometry{
        {"dies", QJsonArray{QJsonObject{{"die_id", "A"}}, QJsonObject{{"die_id", "B"}}}}};
    try {
        auto model =
            spike::readback(file.readAll().toStdString(), "diagnostic-A", "diagnostic-B", geometry);
        std::cout << QJsonDocument(model).toJson().toStdString();
    } catch (const std::exception& e) {
        std::cout << "REJECTED: " << e.what() << '\n';
        return 3;
    }
}
