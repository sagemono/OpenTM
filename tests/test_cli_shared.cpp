#include "fake_dex.h"

#include <tm_launch/launch.h>
#include <tm_launch/single_instance.h>
#include <tm_server/rpc_server.h>
#include <tm_session/remote_session.h>
#include <tm_session/target_session.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>

#include <optional>

using fake::fake_dex;
using fake::wait_for;

namespace {

void ensure_app() {
    if (QCoreApplication::instance()) return;
    static int   argc = 1;
    static char  name[] = "tm_core_tests";
    static char* argv[] = {name, nullptr};
    new QCoreApplication(argc, argv);
}

quint16 free_port() {
    QTcpServer s;
    REQUIRE(s.listen(QHostAddress::LocalHost));
    return s.serverPort();
}

struct result { int code = -1; QString text; };

// opentm_cli looks for the tray of the user, which is not to be the one of whoever runs the tests
struct other_user {
    QByteArray before = qgetenv("USER");
    other_user()  { qputenv("USER", "opentm-test-" + QByteArray::number(QCoreApplication::applicationPid())); }
    ~other_user() { if (before.isEmpty()) qunsetenv("USER"); else qputenv("USER", before); }
};

struct fake_tray {
    opentm::tm_launch::single_instance socket;
    QStringList                        asked;

    fake_tray(bool server_running, quint16 port) {
        QObject::connect(&socket, &opentm::tm_launch::single_instance::request_received, [this, server_running, port](const QByteArray& line, QLocalSocket* peer) {
            asked << QJsonDocument::fromJson(line).object().value("method").toString();
            peer->write(QJsonDocument(QJsonObject{{"ok", true}, {"server_running", server_running}, {"port", port}}).toJson(QJsonDocument::Compact) + "\n");
        });
        REQUIRE(socket.acquire(QLatin1String(opentm::tm_launch::supervisor_socket)));
    }
};

struct setup {
    other_user                    user;
    fake_dex                      console;
    opentm::tm_server::rpc_server server;
    quint16                       port = free_port();
    QTemporaryDir                 dir;
    std::optional<fake_tray>      tray;

    setup() {
        console.answers_load = true;
        server.set_allow_mutating(true);
        REQUIRE(server.listen_tcp(port));
        QFile f(dir.filePath("game.self"));
        REQUIRE(f.open(QIODevice::WriteOnly));
    }

    void run_tray(bool on) {
        if (on && !tray) tray.emplace(true, port);
        if (!on) tray.reset();
    }

    // the server and the console run in this process, so it must not block
    result cli(const QStringList& more, bool shared = true) {
        QProcess p;
        p.setWorkingDirectory(dir.path());
        p.setProcessChannelMode(QProcess::MergedChannels);
        run_tray(shared);
        QStringList args{"--quiet", "--linger", "0", "--timeout", "5", "--run-timeout", "2"};
        if (!more.contains("--target") && !more.contains("--host")) args << "--target" << QStringLiteral("127.0.0.1:%1").arg(console.port) << "--type" << "dex";
        p.start(QStringLiteral(OPENTM_CLI), args + more);
        wait_for([&] { return p.state() == QProcess::NotRunning; }, 15000);
        return {p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1, QString::fromLocal8Bit(p.readAll())};
    }
};

QByteArray bytes(const std::vector<std::byte>& v) { return {reinterpret_cast<const char*>(v.data()), static_cast<qsizetype>(v.size())}; }

} // namespace

TEST_CASE("opentm_cli leaves a shared connection on the server", "[cli]") {
    ensure_app();
    setup s;
    const auto first = s.cli({"--load", "game.self"});
    INFO(first.text.toStdString());
    CHECK(first.code == 0);
    CHECK(s.console.loads == 1);
    CHECK(bytes(s.console.last_load).contains("/app_home/game.self"));
    CHECK(s.console.connections == 1);
    REQUIRE(s.console.sock);
    CHECK(s.console.sock->state() == QAbstractSocket::ConnectedState);

    // the server runs in another folder than the command
    const auto folder = [&] { return s.server.findChild<opentm::tm_ui::target_session*>()->target().file_server_dir; };
    CHECK(QDir(folder()) == QDir(s.dir.path()));
    REQUIRE(QDir(s.dir.path()).mkdir("sub"));
    CHECK(s.cli({"--load", "/app_home/game.self", "--serve", "sub"}).code == 0);
    CHECK(QDir(folder()) == QDir(s.dir.filePath("sub")));
    s.console.loads = 1;

    const auto second = s.cli({"--load", "game.self"});   // takes the same one
    INFO(second.text.toStdString());
    CHECK(second.code == 0);
    CHECK(s.console.loads == 2);
    CHECK(s.console.connections == 1);
}

TEST_CASE("opentm_cli says when the shared way does not work", "[cli]") {
    ensure_app();
    setup s;
    SECTION("the server does not allow it") {
        s.server.set_allow_mutating(false);
        const auto r = s.cli({"--load", "game.self"});
        INFO(r.text.toStdString());
        CHECK(r.code == 4);
        CHECK(s.console.loads == 0);
    }
    SECTION("there is no such file") {
        const auto r = s.cli({"--load", "none.self"});
        CHECK(r.code == 1);
        CHECK(s.console.connections == 0);
    }
    SECTION("there is no server") {
        s.port = free_port();
        const auto r = s.cli({"--ps"});
        INFO(r.text.toStdString());
        CHECK(r.code == 2);
        CHECK(r.text.contains("does not answer"));
        CHECK(s.console.connections == 0);
    }
}

TEST_CASE("opentm_cli uses the session server of the tray if it runs", "[cli]") {
    ensure_app();
    setup s;
    const auto still_connected = [&] { return s.console.sock && s.console.sock->state() == QAbstractSocket::ConnectedState; };
    SECTION("it runs") {
        const fake_tray tray(true, s.port);
        const auto r = s.cli({"--load", "game.self"}, false);
        INFO(r.text.toStdString());
        CHECK(r.code == 0);
        CHECK(r.text.contains("using the session server"));
        CHECK(s.server.findChild<opentm::tm_ui::target_session*>() != nullptr);
        CHECK(s.cli({"--load", "game.self"}, false).code == 0);
        CHECK(s.console.loads == 2);
        CHECK(s.console.connections == 1);
        CHECK_FALSE(wait_for([&] { return !still_connected(); }, 500));
        CHECK(tray.asked == QStringList{"status", "status"});   // nothing started, nothing stopped
    }
    SECTION("the tray has none") {
        const fake_tray tray(false, s.port);
        const auto r = s.cli({"--load", "game.self"}, false);
        INFO(r.text.toStdString());
        CHECK(r.code == 0);
        CHECK(r.text.contains("connecting directly"));
        CHECK(s.console.loads == 1);
        CHECK(s.server.findChild<opentm::tm_ui::target_session*>() == nullptr);
        CHECK(wait_for([&] { return !still_connected(); }, 2000));
        CHECK(tray.asked == QStringList{"status"});
    }
}

TEST_CASE("opentm_cli takes port, type and address from the connection the server has", "[cli]") {
    ensure_app();
    setup s;
    CHECK(s.cli({"--ps"}).code == 0);
    REQUIRE(s.console.connections == 1);
    auto more = GENERATE(QStringList{"--target", "127.0.0.1"}, QStringList{"--target", "localhost"}, QStringList{"--target", "127.0.0.1:PORT"},
                         QStringList{"--target", "localhost:PORT", "--type", "dex"}, QStringList{"--host", "127.0.0.1"});
    more.replaceInStrings("PORT", QString::number(s.console.port));   // another one each time
    const auto r = s.cli(more + QStringList{"--load", "game.self"});
    INFO(more.join(' ').toStdString() << "\n" << r.text.toStdString());
    CHECK(r.code == 0);
    CHECK(s.console.loads == 1);
    CHECK(s.console.connections == 1);
    CHECK(s.server.findChildren<opentm::tm_ui::target_session*>().size() == 1);
}

TEST_CASE("opentm_cli still takes --host", "[cli]") {
    ensure_app();
    setup s;
    const QStringList host{"--host", "127.0.0.1", "--port", QString::number(s.console.port), "--type", "dex"};
    const auto r = s.cli(host + QStringList{"--load", "game.self"}, GENERATE(false, true));
    INFO(r.text.toStdString());
    CHECK(r.code == 0);
    CHECK(s.console.loads == 1);
    CHECK(r.text.contains("--host is deprecated"));
    CHECK(s.cli(host + QStringList{"--target", "a", "--ps"}).code == 1);
    const auto help = s.cli({"--help"}).text;
    CHECK(help.contains("--target <"));
    CHECK_FALSE(help.contains("--host"));
}

TEST_CASE("opentm_cli finds the program the same way with and without a server", "[cli]") {
    ensure_app();
    setup s;
    const bool shared = GENERATE(false, true);
    REQUIRE(QDir(s.dir.path()).mkdir("sub"));
    REQUIRE(QFile::rename(s.dir.filePath("game.self"), s.dir.filePath("sub/game.self")));
    CHECK(s.cli({"--load", "game.self"}, shared).code == 1);
    CHECK(s.console.connections == 0);
    const bool serve = GENERATE(false, true);
    const auto r = s.cli(serve ? QStringList{"--load", "game.self", "--serve", "sub"} : QStringList{"--load", "sub/game.self"}, shared);
    INFO(r.text.toStdString());
    CHECK(r.code == 0);
    CHECK(s.console.loads == 1);
    CHECK(bytes(s.console.last_load).contains("/app_home/game.self"));
}

TEST_CASE("opentm_cli ends its own connection", "[cli]") {
    ensure_app();
    setup s;
    const auto r = s.cli({"--load", "/app_home/game.self", "--serve", s.dir.path()}, false);
    INFO(r.text.toStdString());
    CHECK(r.code == 0);
    CHECK(s.console.loads == 1);
    CHECK(wait_for([&] { return !s.console.sock || s.console.sock->state() == QAbstractSocket::UnconnectedState; }, 2000));
}

TEST_CASE("a client of the server hears about file operations and refused protocols", "[cli]") {
    ensure_app();
    setup s;
    opentm::tm_ui::remote_session client;
    REQUIRE(client.attach_tcp("127.0.0.1", s.port));
    opentm::tm_ui::target_record r;
    r.id = r.name = "a";
    r.host = "127.0.0.1";
    r.port = s.console.port;
    r.type = opentm::tm_core::target_type::cfw_dex;
    client.set_target(r);
    REQUIRE(wait_for([&] { return s.server.findChild<opentm::tm_ui::target_session*>() != nullptr; }, 3000));
    auto* there = s.server.findChild<opentm::tm_ui::target_session*>();

    QString heard;
    QObject::connect(&client, &opentm::tm_ui::session_api::file_op_finished, [&](const QString& op, quint32 st) { heard = QStringLiteral("%1 %2").arg(op).arg(st, 0, 16); });
    QObject::connect(&client, &opentm::tm_ui::session_api::protocol_rejected, [&](quint32 proto, const QString& name, quint8 st) { heard = QStringLiteral("%1 %2 %3").arg(proto, 0, 16).arg(name).arg(st); });
    emit there->file_op_finished("mkdir", 0x80010009u);
    CHECK(wait_for([&] { return heard == "mkdir 80010009"; }, 3000));
    emit there->protocol_rejected(0x200, "DBGP", 2);
    CHECK(wait_for([&] { return heard == "200 DBGP 2"; }, 3000));
}

TEST_CASE("opentm_cli --stdio gives the program's stdout and stderr, until it ends", "[cli]") {
    ensure_app();
    setup s;
    const bool sdk    = GENERATE(false, true);
    const bool shared = GENERATE(false, true);
    QProcess p;
    p.setWorkingDirectory(s.dir.path());
    QStringList args{"--target", QStringLiteral("127.0.0.1:%1").arg(s.console.port), "--type", "dex", "--serve", ".", "--load", "/app_home/game.self", "--stdio", sdk ? "sdk" : "psl1ght", "--timeout", "5"};
    s.run_tray(shared);
    p.start(QStringLiteral(OPENTM_CLI), args);
    REQUIRE(wait_for([&] { return s.console.loads > 0; }, 8000));
    wait_for([] { return false; }, 200);
    s.console.prints(sdk ? 0 : 1, "out 1\nno end ");
    s.console.prints(sdk ? 1 : 2, "err\n");
    s.console.prints(sdk ? 0 : 1, "of line\n  \xc3\xa4\n");
    CHECK_FALSE(wait_for([&] { return p.state() == QProcess::NotRunning; }, 2500));   // it still runs
    s.console.program_runs = false;
    REQUIRE(wait_for([&] { return p.state() == QProcess::NotRunning; }, 8000));
    const auto err = p.readAllStandardError();
    INFO(err.toStdString());
    CHECK(p.exitCode() == 0);
    CHECK(p.readAllStandardOutput().replace("\r\n", "\n") == "out 1\nno end of line\n  \xc3\xa4\n");
    CHECK(err.contains("err"));
    CHECK(err.contains("the program has ended"));
}

TEST_CASE("opentm_cli --stdio ends with an error if the program cannot run", "[cli]") {
    ensure_app();
    setup s;
    QProcess p;
    QStringList args{"--target", QStringLiteral("127.0.0.1:%1").arg(s.console.port), "--type", "dex", "--load", "/app_home/game.self", "--stdio", "psl1ght", "--quiet", "--timeout", "5"};
    SECTION("the connection is lost") {
        p.start(QStringLiteral(OPENTM_CLI), args);
        REQUIRE(wait_for([&] { return s.console.loads > 0; }, 8000));
        wait_for([] { return false; }, 300);
        s.console.server.close();
        s.console.sock->disconnectFromHost();
        CHECK(wait_for([&] { return p.state() == QProcess::NotRunning; }, 8000));
        CHECK(p.exitCode() == 2);
        CHECK(p.readAllStandardError().contains("lost the connection"));
    }
    SECTION("wrong value") {
        args.replace(args.indexOf("psl1ght"), "x");
        p.start(QStringLiteral(OPENTM_CLI), args);
        CHECK(p.waitForFinished(8000));
        CHECK(p.exitCode() == 1);
    }
    CHECK(p.readAllStandardOutput().isEmpty());
    p.kill();
    p.waitForFinished(2000);
}

#ifdef Q_OS_LINUX   // elsewhere the settings of the user cannot be replaced for a test
TEST_CASE("opentm_cli knows the targets of the target manager", "[cli]") {
    ensure_app();
    const QTemporaryDir home;
    REQUIRE(QDir(home.path()).mkpath("OpenTM"));
    QFile f(home.filePath("OpenTM/OpenTM.conf"));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("[targets]\n1\\host=10.0.0.5\n1\\id=a\n1\\name=PS3Dev\n1\\port=1000\n1\\type=PS3_DBG_DEX\nsize=1\n");
    f.close();
    QProcess p;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("XDG_CONFIG_HOME", home.path());
    p.setProcessEnvironment(env);
    p.start(QStringLiteral(OPENTM_CLI), {"--target", "PS3Dve", "--ps"});
    REQUIRE(p.waitForFinished(15000));
    CHECK(p.exitCode() == 1);
    CHECK(QString::fromLocal8Bit(p.readAllStandardOutput()).contains("PS3Dev  10.0.0.5:1000  DEX"));
}
#endif
