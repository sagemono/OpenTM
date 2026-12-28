#include <catch2/catch_test_macros.hpp>

#include <tm_server/rpc_server.h>
#include <tm_session/debug_controller.h>
#include <tm_session/target_record_codec.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpSocket>

using namespace opentm;
using tm_ui::target_record;

namespace {

void ensure_app() {
    if (QCoreApplication::instance()) return;
    static int   argc = 1;
    static char  name[] = "tm_core_tests";
    static char* argv[] = {name, nullptr};
    new QCoreApplication(argc, argv);
}

struct client {
    tm_server::rpc_server server;
    QTcpSocket            socket;
    int                   id = 0;

    client() {
        quint16 port = 43800;
        while (!server.listen_tcp(port) && port < 43860) ++port;
        socket.connectToHost(QStringLiteral("127.0.0.1"), port);
        QElapsedTimer t;
        t.start();
        while (socket.state() != QAbstractSocket::ConnectedState && t.elapsed() < 2000) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        REQUIRE(socket.state() == QAbstractSocket::ConnectedState);
    }

    QJsonObject call(const QString& method, const QJsonObject& params) {
        socket.write(QJsonDocument(QJsonObject{{"id", ++id}, {"method", method}, {"params", params}}).toJson(QJsonDocument::Compact) + '\n');
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 2000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            while (socket.canReadLine()) {
                const auto o = QJsonDocument::fromJson(socket.readLine()).object();
                if (o.value("id").toInt() == id) return o;
            }
        }
        return {};
    }

    const target_record& record() const {
        const auto sessions = server.findChildren<tm_ui::target_session*>();
        REQUIRE(sessions.size() == 1);
        return sessions.front()->target();
    }
};

} // namespace

TEST_CASE("settings reach a console that is open under another handle", "[rpc_server]") {
    ensure_app();
    client c;
    // the debugger comes first, without settings
    REQUIRE(c.call("target.open", {{"id", "127.0.0.9:1000"}, {"host", "127.0.0.9"}, {"port", 1000}, {"type", "PS3_DBG_DEX"}, {"serve_dir", "/tmp"}}).value("ok").toBool());

    target_record r;
    r.id   = QStringLiteral("from-the-target-manager");
    r.name = QStringLiteral("my console");
    r.host = QStringLiteral("127.0.0.9");
    r.port = 1000;
    r.type = tm_core::target_type::cfw_dex;
    r.mac  = QStringLiteral("00:11:22:33:44:55");
    r.reset_mode = target_record::reset_ssm_mode;
    r.reset_kind = target_record::reset_quick_hard;
    const auto open = [&] { return c.call("target.open", {{"record", tm_ui::target_record_to_json(r)}}); };

    auto reply = open();
    CHECK(reply.value("ok").toBool());
    CHECK(reply.value("result").toObject().value("target").toString() == QStringLiteral("127.0.0.9:1000"));
    CHECK(c.record().mac == r.mac);
    CHECK(c.record().reset_mode == r.reset_mode);
    CHECK(c.record().reset_kind == r.reset_kind);
    CHECK(c.record().id == QStringLiteral("127.0.0.9:1000"));
    CHECK(c.record().file_server_dir == QStringLiteral("/tmp"));   // none in the record

    // and so do later edits
    r.reset_kind = target_record::reset_quick_soft;
    r.file_server_dir = QStringLiteral("/tmp/other");
    open();
    CHECK(c.record().reset_kind == target_record::reset_quick_soft);
    CHECK(c.record().file_server_dir == QStringLiteral("/tmp/other"));

    // a client without settings leaves them alone
    c.call("target.open", {{"id", "x"}, {"host", "127.0.0.9"}, {"port", 1000}, {"type", "PS3_DBG_DEX"}});
    CHECK(c.record().reset_kind == target_record::reset_quick_soft);
    CHECK(c.record().mac == r.mac);
}
