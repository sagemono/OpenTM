#include "command_line.h"
#include "debugger_window.h"

#include <tm_launch/launch.h>
#include <tm_session/app_settings.h>
#include <tm_session/find_target.h>
#include <tm_session/session_factory.h>
#include <tm_session/stored_targets.h>

#include <QApplication>
#include <QHostInfo>
#ifdef Q_OS_WIN
#include <QMessageBox>
#endif
#include <QTextStream>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("OpenTM");
    QCoreApplication::setApplicationName("OpenTM Debugger");

    QTextStream out(stdout);
    const auto say = [&out](const QString& text) {
#ifdef Q_OS_WIN
        QMessageBox::information(nullptr, QStringLiteral("OpenTM Debugger"), text);   // no console there
#endif
        out << text << Qt::endl;
    };

    auto settings = opentm::tm_ui::app_settings();
    const auto stored = opentm::tm_ui::attachable_targets(settings);
    // before any server is started, so a typing mistake has no side effects
    const auto options = opentm::tm_ui::read_command_line(app.arguments(), stored, [](const QString& host) {
        return QHostInfo::fromName(host).error() == QHostInfo::NoError;
    });
    if (!options.error.isEmpty()) {
#ifdef Q_OS_WIN
        QMessageBox::critical(nullptr, QStringLiteral("OpenTM Debugger"), options.error);
#endif
        QTextStream(stderr) << "error: " << options.error << Qt::endl;
        return 1;
    }
    if (options.help) {
        say(options.help_text);
        return 0;
    }
    if (options.list_targets) {
        say(stored.isEmpty() ? QStringLiteral("No targets are stored in the target manager.") : opentm::tm_ui::describe_targets(stored));
        return 0;
    }

    opentm::tm_ui::session_backend backend;
    if (options.standalone) {
        // left in_process on purpose
    } else if (!options.server_local.isEmpty()) {
        backend.k = opentm::tm_ui::session_backend::kind::remote_local;
        backend.local_name = options.server_local;
    } else if (!options.server.isEmpty()) {
        backend.k = opentm::tm_ui::session_backend::kind::remote_tcp;
        const auto value = options.server;
        const int colon = value.lastIndexOf(QLatin1Char(':'));
        if (colon > 0) {
            backend.host = value.left(colon);
            backend.port = static_cast<quint16>(value.mid(colon + 1).toUShort());
        } else {
            backend.host = value;
        }
    } else {
        // the usual case: join whatever the target manager is already using
        QString err;
        quint16 port = 0;
        if (opentm::tm_launch::ensure_supervisor(&err)) {
            // the supervisor keeps the old server alive across rebuilds
            port = options.restart_server ? opentm::tm_launch::restart_server(&err) : opentm::tm_launch::ensure_server(&err);
        }
        if (port != 0) {
            backend.k    = opentm::tm_ui::session_backend::kind::remote_tcp;
            backend.host = QStringLiteral("127.0.0.1");
            backend.port = port;
            backend.start_server = [](QString* why) -> quint16 {
                return opentm::tm_launch::ensure_supervisor(why) ? opentm::tm_launch::ensure_server(why) : quint16{0};
            };
        } else {
            backend.fallback_reason =
                QStringLiteral("no session server (%1); holding the session here, which the console will refuse if the target manager has it").arg(err);
            out << "note: " << backend.fallback_reason << Qt::endl;
        }
    }

    opentm::tm_ui::debugger_window w(backend, options.target, options.startup);
    w.show();
    const int code = app.exec();
    // the window of the target manager would lose them under its feet
    if (w.ends_background() && !opentm::tm_launch::gui_running()) opentm::tm_launch::quit_supervisor();
    return code;
}
