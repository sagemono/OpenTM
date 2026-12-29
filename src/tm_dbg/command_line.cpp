#include "command_line.h"

#include <tm_core/target_type.h>
#include <tm_session/find_target.h>

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QObject>

namespace opentm::tm_ui {

namespace {

bool is_on_console(const QString& path) {
    return path.startsWith(QLatin1String("/dev_")) || path.startsWith(QLatin1String("/app_home/")) || path.startsWith(QLatin1String("/host_root/"));
}

} // namespace

command_line read_command_line(const QStringList& arguments, const QList<target_record>& stored, const std::function<bool(const QString& host)>& known_host) {
    QCommandLineParser p;
    p.setApplicationDescription(QStringLiteral(
        "PPU debugger for PS3 devkits and DEX consoles.\n\n"
        "By default this attaches to a session the OpenTM session server already "
        "owns, so the target manager and the debugger can hold the same console "
        "at once. A console only accepts one registration per connection, so "
        "--standalone will be refused a session while the target manager has one.\n\n"
        "  opentm_dbg --target PS3Dev --load build/game.self --reset -- arg1 arg2\n"
        "  opentm_dbg --target PS3Dev --process game"));

    const QCommandLineOption o_help({QStringLiteral("h"), QStringLiteral("help")}, QStringLiteral("Show this help."));
    const QCommandLineOption o_target(QStringLiteral("target"),
        QStringLiteral("Console to attach to: the name of a target stored in the target manager, or an address with an optional port."), QStringLiteral("name|host[:port]"));
    const QCommandLineOption o_list(QStringLiteral("list-targets"),
        QStringLiteral("Print the targets stored in the target manager."));
    const QCommandLineOption o_port(QStringLiteral("port"),
        QStringLiteral("Console port. Defaults to the one of the stored target, or the type's usual port."), QStringLiteral("n"));
    const QCommandLineOption o_type(QStringLiteral("type"),
        QStringLiteral("Target type: 'dex' (PS3_DBG_DEX, port 1000) for debug stations and consoles on DEX firmware, "
                       "'decr' (PS3_DEH_TCP, port 8530) for a DECR devkit. "
                       "Without it the stored target or the port decides, and any other port means decr."),
        QStringLiteral("dex|decr"));
    const QCommandLineOption o_load(QStringLiteral("load"),
        QStringLiteral("Load this .self for debugging once the console is ready, and stop at main(). A path like /dev_hdd0/... is on the console. "
                       "What follows '--' goes to the program. Without --target: the only console open on the session server, or the one selected last."),
        QStringLiteral("file"));
    const QCommandLineOption o_reset(QStringLiteral("reset"),
        QStringLiteral("With --load: restart the console first, in the way chosen at the Reset button."));
    const QCommandLineOption o_serve(QStringLiteral("serve"),
        QStringLiteral("With --load: directory shown to the program as /app_home. Defaults to the one the file is in."), QStringLiteral("dir"));
    const QCommandLineOption o_entry(QStringLiteral("stop-at-entry"),
        QStringLiteral("With --load: stop at the very first instruction instead of main()."));
    const QCommandLineOption o_process(QStringLiteral("process"),
        QStringLiteral("Attach to this running program, and wait for it if it is not running yet. The id as shown in the target manager, like 0x1000500."),
        QStringLiteral("name|id"));
    const QCommandLineOption o_standalone(QStringLiteral("standalone"),
        QStringLiteral("Own the session in this process instead of attaching through the server."));
    const QCommandLineOption o_server(QStringLiteral("server"),
        QStringLiteral("Session server to attach through. Defaults to the one of the tray, 127.0.0.1:4300."), QStringLiteral("host:port"));
    const QCommandLineOption o_server_local(QStringLiteral("server-local"),
        QStringLiteral("Same, over a local socket / named pipe."), QStringLiteral("name"));
    const QCommandLineOption o_restart(QStringLiteral("restart-server"),
        QStringLiteral("Restart the session server before attaching, so a rebuilt one is picked up. Drops the sessions the old server held."));
    for (const auto& o : {o_help, o_target, o_list, o_port, o_type, o_load, o_reset, o_serve, o_entry, o_process, o_standalone, o_server, o_server_local, o_restart}) p.addOption(o);
    p.addPositionalArgument(QStringLiteral("arguments"), QStringLiteral("For the program, with --load."), QStringLiteral("[-- arguments...]"));

    command_line out;
    const auto wrong = [&out](const QString& text) { out.error = text; return out; };

    if (!p.parse(arguments)) return wrong(p.errorText());
    if (p.isSet(o_help)) {
        out.help      = true;
        out.help_text = p.helpText();
        return out;
    }
    if (p.isSet(o_list)) {
        out.list_targets = true;
        return out;
    }

    target_query query;
    if (p.isSet(o_port)) {
        bool ok = false;
        query.port = p.value(o_port).toUShort(&ok);
        if (!ok || query.port == 0) return wrong(QObject::tr("--port '%1' is not a port number").arg(p.value(o_port)));
    }
    if (p.isSet(o_type)) {
        query.type = opentm::tm_core::target_type_from_argument(p.value(o_type).toStdString());
        if (!query.type) return wrong(QObject::tr("unknown --type '%1', use dex or decr").arg(p.value(o_type)));
    }

    // the program first: looking up a host can take a moment
    if (!p.isSet(o_load)) {
        for (const auto& o : {o_reset, o_serve, o_entry}) {
            if (p.isSet(o)) return wrong(QObject::tr("--%1 only works together with --load").arg(o.names().front()));
        }
        if (!p.positionalArguments().isEmpty()) return wrong(QObject::tr("unexpected '%1'. To load a program, use --load.").arg(p.positionalArguments().front()));
    } else {
        if (p.isSet(o_process)) return wrong(QObject::tr("--load and --process do not go together"));
        startup_request::program program;
        const auto given = p.value(o_load);
        const bool serves = p.isSet(o_serve);
        if (serves) {
            const QFileInfo dir(p.value(o_serve));
            if (!dir.isDir()) return wrong(QObject::tr("there is no directory '%1'").arg(p.value(o_serve)));
            program.serve_dir = dir.absoluteFilePath();
        }
        if (is_on_console(given)) {
            program.path = given;
        } else {
            const QFileInfo file(given);
            if (!file.isFile()) return wrong(QObject::tr("there is no file '%1'").arg(given));
            program.host_file = file.absoluteFilePath();
            program.path      = program.host_file;
            if (serves) {
                const auto inside = QDir(QFileInfo(program.serve_dir).canonicalFilePath()).relativeFilePath(file.canonicalFilePath());
                if (inside.startsWith(QLatin1String("../")) || QDir::isAbsolutePath(inside)) {
                    return wrong(QObject::tr("the console cannot read '%1', it is not in the --serve directory").arg(given));
                }
                program.path = QStringLiteral("/app_home/") + inside;
            } else {
                program.serve_dir = file.absolutePath();
            }
        }
        program.arguments     = p.positionalArguments();
        program.reset         = p.isSet(o_reset);
        program.stop_at_entry = p.isSet(o_entry);
        out.startup.load = program;
    }
    if (p.isSet(o_process)) {
        startup_request::process process;
        process.name = p.value(o_process).trimmed();
        if (process.name.isEmpty()) return wrong(QObject::tr("--process needs a name or an id"));
        const bool hex = process.name.startsWith(QLatin1String("0x"), Qt::CaseInsensitive);
        bool ok = false;
        const auto pid = process.name.toUInt(&ok, hex ? 16 : 10);
        if (ok) process.pid = pid;
        else if (hex) return wrong(QObject::tr("--process '%1' is not a process id").arg(process.name));
        out.startup.attach_to = process;
    }

    if (p.isSet(o_target)) {
        const auto found = find_target(stored, {p.value(o_target), query.port, query.type}, known_host);
        if (!found.target) return wrong(found.error);
        out.target = *found.target;
    } else if (p.isSet(o_port) || p.isSet(o_type)) {
        return wrong(QObject::tr("--port and --type need a --target"));
    }

    out.standalone     = p.isSet(o_standalone);
    out.restart_server = p.isSet(o_restart);
    out.server         = p.value(o_server);
    out.server_local   = p.value(o_server_local);
    return out;
}

} // namespace opentm::tm_ui
