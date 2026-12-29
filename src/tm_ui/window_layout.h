#pragma once

#include <QString>

class QMainWindow;

namespace opentm::tm_ui {

// Size, position, maximized or not, and the panes of a window, kept in the settings of the program.
struct window_layout {
    QString geometry_key;
    QString panes_key;
    int     version = 0;   // of the panes; another one is not restored

    void save(const QMainWindow& window) const;
    bool restore(QMainWindow& window) const;   // false if there are panes, but they do not fit
};

} // namespace opentm::tm_ui
