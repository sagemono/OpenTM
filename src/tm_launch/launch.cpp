#include "launch.h"

#include "single_instance.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QThread>

namespace opentm::tm_launch {

namespace {

QByteArray verb(const char* name) {
    return QJsonDocument(QJsonObject{{"method", QLatin1String(name)}}).toJson(QJsonDocument::Compact);
}

} // namespace

QString sibling_executable(const QString& base_name) {
#ifdef Q_OS_WIN
    const QString exe = base_name + QStringLiteral(".exe");
#else
    const QString exe = base_name;
#endif
    QStringList dirs{QCoreApplication::applicationDirPath()};
#ifdef Q_OS_MACOS
    // OpenTM.app holds every binary. In the build tree only the window is a
    // bundle, so look out of it for the others and into it for the window.
    const QDir here(QCoreApplication::applicationDirPath());
    dirs << here.absoluteFilePath(QStringLiteral("../../.."))
         << here.absoluteFilePath(base_name + QStringLiteral(".app/Contents/MacOS"));
#endif
    for (const auto& d : dirs) {
        const QFileInfo fi(QDir(d).absoluteFilePath(exe));
        if (fi.isExecutable() && fi.isFile()) return fi.absoluteFilePath();
    }
    return QStandardPaths::findExecutable(base_name);
}

bool ensure_supervisor(QString* err, int wait_ms) {
    if (!single_instance::request(QLatin1String(supervisor_socket), verb("status"), 800).isEmpty()) {
        return true;   // already up
    }

    const auto exe = sibling_executable(QStringLiteral("opentm_tray"));
    if (exe.isEmpty()) {
        if (err) {
            *err = QStringLiteral("opentm_tray is not in %1 (running %2). All three " "binaries must live in the same directory.").arg(QCoreApplication::applicationDirPath(), QCoreApplication::applicationFilePath());
        }
        return false;
    }

    if (!QProcess::startDetached(exe, {QStringLiteral("--no-gui")})) {
        if (err) *err = QStringLiteral("could not start %1").arg(exe);
        return false;
    }

    QDeadlineTimer deadline(wait_ms);
    while (!deadline.hasExpired()) {
        if (!single_instance::request(QLatin1String(supervisor_socket), verb("status"), 400).isEmpty()) {
            return true;
        }
        QThread::msleep(100);
    }
    if (err) {
        *err = QStringLiteral("%1 started but did not answer within %2ms").arg(exe).arg(wait_ms);
    }
    return false;
}

quint16 ensure_server(QString* err) {
    const auto reply = single_instance::request(
        QLatin1String(supervisor_socket), verb("ensure_server"), 15000);
    if (reply.isEmpty()) {
        if (err) *err = QStringLiteral("supervisor did not answer");
        return 0;
    }
    const auto obj = QJsonDocument::fromJson(reply).object();
    if (!obj.value("ok").toBool()) {
        if (err) {
            *err = obj.value("error").toString(QStringLiteral("supervisor could not start a server"));
        }
        return 0;
    }
    // the supervisor answers when the process runs, which can be before it listens
    constexpr int wait_ms = 5000;
    const auto port = static_cast<quint16>(obj.value("port").toInt());
    if (!wait_until_listening(port, wait_ms)) {
        if (err) *err = QStringLiteral("the session server does not listen on port %1 after %2ms").arg(port).arg(wait_ms);
        return 0;
    }
    return port;
}

quint16 running_server() {
    const auto status = QJsonDocument::fromJson(single_instance::request(QLatin1String(supervisor_socket), verb("status"))).object();
    return status.value("server_running").toBool() ? static_cast<quint16>(status.value("port").toInt()) : 0;
}

bool wait_until_listening(quint16 port, int wait_ms) {
    QDeadlineTimer deadline(wait_ms);
    do {
        QTcpSocket s;
        s.connectToHost(QHostAddress::LocalHost, port);
        // macOS says connected first when nobody listens there, but then there is no peer
        if (s.waitForConnected(500) && s.peerPort() != 0) return true;
        QThread::msleep(50);
    } while (!deadline.hasExpired());
    return false;
}

quint16 restart_server(QString* err) {
    const auto stopped = single_instance::request(
        QLatin1String(supervisor_socket), verb("stop_server"), 15000);
    if (stopped.isEmpty()) {
        if (err) *err = QStringLiteral("supervisor did not answer");
        return 0;
    }
    return ensure_server(err);
}

bool quit_supervisor() {
    const QJsonObject request{{"method", "quit"}, {"gui_is_closing", true}};
    return !single_instance::request(QLatin1String(supervisor_socket), QJsonDocument(request).toJson(QJsonDocument::Compact), 1500).isEmpty();
}

bool gui_running() {
    // it says ok to anything
    return !single_instance::request(QLatin1String(gui_socket), "status", 500).isEmpty();
}

} // namespace opentm::tm_launch
