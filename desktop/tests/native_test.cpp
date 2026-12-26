#include "NativeFieldSession.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
void check(bool ok) {
    if (!ok)
        throw std::runtime_error("native regression failed");
}
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const std::string mode = argc > 1 ? argv[1] : "positive";
    try {
        QFile fixture(NATIVE_FIXTURE);
        check(fixture.open(QIODevice::ReadOnly));
        auto bytes = fixture.readAll();
        auto f = spike::decode_native(bytes.toStdString());
        if (mode == "positive") {
            check(f.locate({0.5, 0.5, 0.5}) == 0);
            check(f.temperatures.at(*f.locate({1.5, 0.5, 0.5})) == 302);
            check(f.peak() == 1 && f.center(1) == std::array<double, 3>{1.5, 0.5, 0.5});
            check(f.dies.size() == 2);
        }
        if (mode == "face")
            check(!f.locate({1, 0.5, 0.5}));
        if (mode == "outside")
            check(!f.locate({-1, 0.5, 0.5}));
        QTemporaryDir dir;
        check(dir.isValid());
        chipcae::desktop::NativeFieldSession session;
        if (mode == "truncated" || mode == "trailing") {
            const auto bad =
                mode == "truncated" ? bytes.left(bytes.size() / 2) : bytes + " garbage";
            QFile file(dir.filePath("bad.field"));
            check(file.open(QIODevice::WriteOnly));
            file.write(bad);
            file.close();
            check(!session.open(file.fileName()) && !session.error.isEmpty());
        }
        if (mode == "sha")
            check(!session.open(NATIVE_FIXTURE, "wrong-sha"));
        check(session.open(NATIVE_FIXTURE));
        std::cout << "positive, face, outside, truncated, trailing, sha: PASS\n";
    } catch (const std::exception& e) {
        std::cerr << e.what();
        return 1;
    }
}
