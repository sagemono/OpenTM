#include "icons.h"

#include <QPainter>
#include <QPixmap>
#include <QSvgRenderer>

// The linker leaves the icons out of a program unless something in this library asks for them.
// Has to be outside of the namespace.
static const bool icons_loaded = [] { Q_INIT_RESOURCE(icons); return true; }();

namespace opentm::tm_ui {

QIcon app_icon(const QString& name) {
    QIcon icon;
    // Not QIcon(path): that needs the SVG plugin at run time, and shows nothing if a package lacks it.
    QSvgRenderer svg(QStringLiteral(":/icons/%1.svg").arg(name));
    if (!svg.isValid()) {
        qWarning("OpenTM: there is no icon '%s'", qUtf8Printable(name));
        return icon;
    }
    // 16, 20 and 24 at 100, 125, 150, 175 and 200 %, and larger ones for the tray
    for (int size : {16, 20, 24, 25, 28, 30, 32, 35, 36, 40, 42, 48, 64, 128}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        svg.render(&p, QRectF(0, 0, size, size));
        p.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

} // namespace opentm::tm_ui
