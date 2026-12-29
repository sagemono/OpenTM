#pragma once

#include <QString>

namespace opentm::tm_ui {

// whether a program to load is on the console already, or is a file of this computer
inline bool is_console_path(const QString& path) {
    for (const auto* start : {"/dev_", "/app_home/", "/host_root/"}) {
        if (path.startsWith(QLatin1String(start))) return true;
    }
    return false;
}

} // namespace opentm::tm_ui
