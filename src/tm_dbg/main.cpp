#include "debugger_window.h"

#include <tm_core/target_type.h>
#include <tm_launch/launch.h>
#include <tm_session/session_factory.h>
#include <tm_session/target_address.h>
#include <tm_session/target_record.h>

#include <QApplication>
#include <QCommandLineParser>
#ifdef Q_OS_WIN
#include <QMessageBox>
#endif
#include <QTextStream>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("OpenTM");
    QCoreApplication::setApplicationName("OpenTM Debugger");

    QTextStream out(stdout);

    QCommandLineParser p;
    p.setApplicationDescription(QStringLiteral(
        "PPU debugger for PS3 devkits and DEX consoles.\n\n"
        "By default this attaches to a session the OpenTM session server already "
        "owns, so the target manager and the debugger can hold the same console "
        "at once. A console only accepts one registration per connection, so "
        "--standalone will be refused a session while the target manager has one."));
    p.addHelpOption();

    const QCommandLineOption o_target(QStringLiteral("target"),
        QStringLiteral("Console to attach to, with an optional port."), QStringLiteral("host[:port]"));
    const QCommandLineOption o_port(QStringLiteral("port"),
        QStringLiteral("Console port. Defaults to the type's usual port."), QStringLiteral("n"));
    const QCommandLineOption o_type(QStringLiteral("type"),
        QStringLiteral("Target type: 'dex' (PS3_DBG_DEX, port 1000) for debug stations and consoles on DEX firmware, "
                       "'decr' (PS3_DEH_TCP, port 8530) for a DECR devkit. "
                       "Without it the port decides, and any other port means decr."),
        QStringLiteral("dex|decr"));
    const QCommandLineOption o_standalone(QStringLiteral("standalone"),
        QStringLiteral("Own the session in this process instead of attaching through the server."));
    const QCommandLineOption o_server(QStringLiteral("server"),
        QStringLiteral("Session server to attach through."), QStringLiteral("host:port"),
        QStringLiteral("127.0.0.1:4300"));
    const QCommandLineOption o_server_local(QStringLiteral("server-local"),
        QStringLiteral("Same, over a local socket / named pipe."), QStringLiteral("name"));
    const QCommandLineOption o_restart(QStringLiteral("restart-server"),
        QStringLiteral("Restart the session server before attaching, so a rebuilt one is picked up. Drops the sessions the old server held."));
    p.addOption(o_target);
    p.addOption(o_port);
    p.addOption(o_type);
    p.addOption(o_standalone);
    p.addOption(o_server);
    p.addOption(o_server_local);
    p.addOption(o_restart);
    p.process(app);

    // before any server is started, so a typing mistake has no side effects
    opentm::tm_ui::target_record record;
    const auto usage_error = [](const QString& text) {
#ifdef Q_OS_WIN
        QMessageBox::critical(nullptr, QStringLiteral("OpenTM Debugger"), text);   // no console there
#endif
        QTextStream(stderr) << "error: " << text << Qt::endl;
        return 1;
    };
    quint16 port_given = 0;
    if (p.isSet(o_target)) {
        const auto address = opentm::tm_ui::parse_target_address(p.value(o_target));
        if (!address) return usage_error(QStringLiteral("--target '%1' is not host or host:port").arg(p.value(o_target)));
        record.host = address->host;
        port_given  = address->port;
    }
    if (p.isSet(o_port)) {
        bool ok = false;
        port_given = p.value(o_port).toUShort(&ok);
        if (!ok || port_given == 0) return usage_error(QStringLiteral("--port '%1' is not a port number").arg(p.value(o_port)));
    }
    if (p.isSet(o_type)) {
        const auto t = opentm::tm_core::target_type_from_argument(p.value(o_type).toStdString());
        if (!t) return usage_error(QStringLiteral("unknown --type '%1', use dex or decr").arg(p.value(o_type)));
        record.type = *t;
    } else if (const auto t = opentm::tm_core::target_type_for_port(port_given); t != opentm::tm_core::target_type::unknown) {
        record.type = t;
    }
    record.port = port_given != 0 ? port_given : opentm::tm_core::default_deci3_port(record.type);
    if (!record.host.isEmpty()) {
        record.name = opentm::tm_ui::format_target_address(record.host, record.port);
        record.id   = record.name;
    }

    opentm::tm_ui::session_backend backend;
    if (p.isSet(o_standalone)) {
        // left in_process on purpose
    } else if (p.isSet(o_server_local)) {
        backend.k = opentm::tm_ui::session_backend::kind::remote_local;
        backend.local_name = p.value(o_server_local);
    } else if (p.isSet(o_server)) {
        backend.k = opentm::tm_ui::session_backend::kind::remote_tcp;
        const auto value = p.value(o_server);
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
            port = p.isSet(o_restart) ? opentm::tm_launch::restart_server(&err) : opentm::tm_launch::ensure_server(&err);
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

    opentm::tm_ui::debugger_window w(backend, record);
    w.show();
    const int code = app.exec();
    // the window of the target manager would lose them under its feet
    if (w.ends_background() && !opentm::tm_launch::gui_running()) opentm::tm_launch::quit_supervisor();
    return code;
}
