#include "window_layout.h"

#include <QEvent>
#include <QGuiApplication>
#include <QMainWindow>
#include <QSettings>
#include <QTimer>
#include <QWindow>

namespace opentm::tm_ui {

namespace {

// Qt 6.2 on X11 does not tell the window manager that a new window is maximized: it comes up in its
// normal size, whatever isMaximized() says. So open it that way, and maximize it when it is on the
// screen: a request before that is lost, or the title bar is missing from the normal size later.
class maximize_when_open : public QObject {
public:
    explicit maximize_when_open(QMainWindow& window) : QObject(&window), window_(window) {
        window.setWindowState(Qt::WindowNoState);
        window.installEventFilter(this);
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        auto* handle = window_.windowHandle();
        if (watched == &window_ && event->type() == QEvent::Show && handle) {
            window_.removeEventFilter(this);
            handle->installEventFilter(this);   // only this one hears of Expose
        } else if (watched == handle && (event->type() == QEvent::Expose || event->type() == QEvent::WindowStateChange)) {
            QTimer::singleShot(0, this, [this] { maximize(); });   // after the event itself is handled
        }
        return QObject::eventFilter(watched, event);
    }

private:
    void maximize() {
        auto* handle = window_.windowHandle();
        // it can count as minimized for a moment while it opens
        if (done_ || !handle || !handle->isExposed() || window_.isMinimized()) return;
        done_ = true;
        handle->removeEventFilter(this);
        window_.setWindowState(window_.windowState() | Qt::WindowMaximized);
        deleteLater();
    }

    QMainWindow& window_;
    bool         done_ = false;
};

} // namespace

void window_layout::save(const QMainWindow& window) const {
    QSettings s;
    s.setValue(geometry_key, window.saveGeometry());
    s.setValue(panes_key, window.saveState(version));
}

bool window_layout::restore(QMainWindow& window) const {
    const QSettings s;
    window.restoreGeometry(s.value(geometry_key).toByteArray());   // first: the panes share this size
    if (window.isMaximized() && QGuiApplication::platformName() == QLatin1String("xcb")) new maximize_when_open(window);
    const auto panes = s.value(panes_key).toByteArray();
    return panes.isEmpty() || window.restoreState(panes, version);
}

} // namespace opentm::tm_ui
