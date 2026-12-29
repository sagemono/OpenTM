#pragma once

#include <QCoreApplication>
#include <QSettings>

namespace opentm::tm_ui {

// the settings of the target manager, also from another program
inline QSettings app_settings() {
    return QSettings(QSettings::defaultFormat(), QSettings::UserScope, QCoreApplication::organizationName(), QStringLiteral("OpenTM"));
}

} // namespace opentm::tm_ui
