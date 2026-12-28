#pragma once

#include <QApplication>
#include <QStandardPaths>

// one application for all window tests, without a display and without the settings of the user
inline void ensure_app() {
    if (QCoreApplication::instance()) return;
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    static int   argc = 1;
    static char  name[] = "tm_dbg_tests";
    static char* argv[] = {name, nullptr};
    new QApplication(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("opentm-tests"));
    QCoreApplication::setApplicationName(QStringLiteral("tm_dbg_tests"));
}
