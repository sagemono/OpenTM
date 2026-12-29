#pragma once

#include <QApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

// one application for all window tests, without a display and without the settings of the user
inline void ensure_app() {
    if (QCoreApplication::instance()) return;
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    static int   argc = 1;
    static char  name[] = "tm_dbg_tests";
    static char* argv[] = {name, nullptr};
    new QApplication(argc, argv);
    // of its own for each process, as ctest can run several at once
    static const QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QCoreApplication::setOrganizationName(QStringLiteral("opentm-tests"));
    QCoreApplication::setApplicationName(QStringLiteral("tm_dbg_tests"));
}
