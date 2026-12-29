#include "qt_app.h"

#include <catch2/catch_test_macros.hpp>

#include <tm_ui/icons.h>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QImage>
#include <QRegularExpression>
#include <QSet>

using namespace opentm::tm_ui;

namespace {

QStringList all_icons() {
    QStringList out;
    for (const auto& f : QDir(QStringLiteral(":/icons")).entryList({QStringLiteral("*.svg")})) out << f.chopped(4);
    return out;
}

} // namespace

TEST_CASE("every icon is drawn, at its real size and with a transparent background", "[icons]") {
    ensure_app();
    const auto names = all_icons();
    REQUIRE(names.size() > 50);
    for (const auto& name : names) {
        INFO(name.toStdString());
        const auto icon = app_icon(name);
        for (int size : {16, 20, 25, 30, 40, 48}) {
            const auto image = icon.pixmap(QSize(size, size), 1.0).toImage();
            CHECK(image.size() == QSize(size, size));
            CHECK(image.pixelColor(0, 0).alpha() == 0);
            int drawn = 0, coloured = 0;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    const auto c = image.pixelColor(x, y);
                    if (c.alpha() < 128) continue;
                    ++drawn;
                    if (c.lightness() > 40 && c.lightness() < 215) ++coloured;   // to be seen on light and dark
                }
            }
            CHECK(drawn > size / 2);
            CHECK(coloured == drawn);
        }
    }
}

TEST_CASE("the icons in the sources and in the resources are the same", "[icons]") {
    ensure_app();
    const auto listed = all_icons();
    const QSet<QString> names(listed.begin(), listed.end());

    QSet<QString> strings;
    static const QRegularExpression used(QStringLiteral("app_icon\\(QStringLiteral\\(\"([^\"]+)\"\\)\\)"));
    static const QRegularExpression string(QStringLiteral("\"([a-z0-9-]+)\""));
    int uses = 0;
    QDirIterator files(QStringLiteral(OPENTM_SOURCE_DIR "/src"), {QStringLiteral("*.cpp")}, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        QFile f(files.next());
        REQUIRE(f.open(QIODevice::ReadOnly));
        const auto text = QString::fromUtf8(f.readAll());
        for (auto it = used.globalMatch(text); it.hasNext();) {
            const auto name = it.next().captured(1);
            INFO(f.fileName().toStdString() << ": " << name.toStdString());
            CHECK(names.contains(name));
            ++uses;
        }
        for (auto it = string.globalMatch(text); it.hasNext();) strings << it.next().captured(1);
    }
    CHECK(uses > 40);
    for (const auto& name : names) {
        INFO("not used: " << name.toStdString());
        CHECK(strings.contains(name));
    }
}

TEST_CASE("an unknown icon is empty", "[icons]") {
    ensure_app();
    CHECK(app_icon(QStringLiteral("no such icon")).isNull());
}
