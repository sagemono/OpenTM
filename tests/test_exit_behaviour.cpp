#include <catch2/catch_test_macros.hpp>

#include <tm_launch/launch.h>
#include <tm_server/rpc_server.h>
#include <tm_session/server_usage.h>
#include <tm_tray/owner_link.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>

#include <chrono>
#include <memory>
#include <thread>

using namespace opentm;
using tm_ui::close_decision;
using tm_ui::close_preference;
using tm_ui::server_usage;

namespace {

void ensure_app() {
    if (QCoreApplication::instance()) return;
    static int   argc = 1;
    static char  name[] = "tm_core_tests";
    static char* argv[] = {name, nullptr};
    new QCoreApplication(argc, argv);
}

template <class F> bool wait_for(F done, int ms = 3000) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    return done();
}

quint16 free_port() {
    QTcpServer s;
    REQUIRE(s.listen(QHostAddress::LocalHost));
    return s.serverPort();
}

tm_ui::session_backend at(quint16 port) {
    tm_ui::session_backend b;
    b.k    = tm_ui::session_backend::kind::remote_tcp;
    b.port = port;
    return b;
}

} // namespace

TEST_CASE("the tray owns a server that starts listening late", "[exit]") {
    ensure_app();
    const auto port = free_port();
    tm_tray::owner_link link;
    link.claim(port);
    REQUIRE_FALSE(wait_for([&] { return link.owned(); }, 350));

    tm_server::rpc_server server;
    server.set_exit_with_owner(true);
    REQUIRE(server.listen_tcp(port));
    REQUIRE(wait_for([&] { return link.owned(); }));

    // the tray does not count as a program that uses the server
    const auto u = tm_ui::ask_server_usage(at(port), 0);
    CHECK(u.st == server_usage::state::known);
    CHECK(u.others == 0);
    CHECK(u.consoles.isEmpty());
}

TEST_CASE("the tray stops asking when the server refuses an owner", "[exit]") {
    ensure_app();
    tm_server::rpc_server server;   // without --exit-with-owner
    const auto port = free_port();
    REQUIRE(server.listen_tcp(port));
    tm_tray::owner_link link;
    int refused = 0;
    QObject::connect(&link, &tm_tray::owner_link::refused, [&] { ++refused; });
    link.claim(port);
    CHECK_FALSE(wait_for([&] { return refused > 1 || link.owned(); }, 500));
    CHECK(refused == 1);
}

TEST_CASE("a released owner link does not come back", "[exit]") {
    ensure_app();
    const auto port = free_port();
    tm_tray::owner_link link;
    link.claim(port);
    link.release();
    tm_server::rpc_server server;
    server.set_exit_with_owner(true);
    REQUIRE(server.listen_tcp(port));
    CHECK_FALSE(wait_for([&] { return link.owned(); }, 350));
}

TEST_CASE("other programs on the server are counted without our own connections", "[exit]") {
    ensure_app();
    tm_server::rpc_server server;
    const auto port = free_port();
    REQUIRE(server.listen_tcp(port));
    QTcpSocket ours, debugger;
    for (auto* s : {&ours, &debugger}) {
        s->connectToHost(QHostAddress::LocalHost, port);
        REQUIRE(wait_for([&] { return s->state() == QAbstractSocket::ConnectedState; }));
    }
    // Each question is a connection too, and the server may notice a little later that it is gone, as on Windows.
    // So give it time before asking again, or the one before is counted every time.
    const auto others = [&](int own, int expected) {
        int n = -1;
        for (int i = 0; i < 20 && n != expected; ++i) {
            wait_for([] { return false; }, 100);
            n = tm_ui::ask_server_usage(at(port), own).others;
        }
        return n;
    };
    CHECK(others(1, 1) == 1);
    CHECK(others(2, 0) == 0);
    CHECK(others(1, 1) == 1);   // the debugger is still counted, and not just somebody on the way out
}

TEST_CASE("a missing and a silent server are told apart", "[exit]") {
    ensure_app();
    CHECK(tm_ui::ask_server_usage(at(free_port()), 0, 300).st == server_usage::state::not_running);
    QTcpServer silent;
    REQUIRE(silent.listen(QHostAddress::LocalHost));
    CHECK(tm_ui::ask_server_usage(at(silent.serverPort()), 0, 300).st == server_usage::state::no_answer);
}

TEST_CASE("there is no session without a server", "[exit]") {
    ensure_app();
    QString err;
    const std::unique_ptr<tm_ui::session_api> none(tm_ui::make_session(at(free_port()), nullptr, &err));
    CHECK(none == nullptr);   // the debugger starts the server again then
    CHECK_FALSE(err.isEmpty());

    tm_server::rpc_server server;
    const auto port = free_port();
    REQUIRE(server.listen_tcp(port));
    const std::unique_ptr<tm_ui::session_api> some(tm_ui::make_session(at(port), nullptr, &err));
    CHECK(some != nullptr);
}

TEST_CASE("a server that needs a moment to listen is waited for", "[exit]") {
    ensure_app();
    const auto port = free_port();
    CHECK_FALSE(tm_launch::wait_until_listening(port, 200));

    bool listens = false;
    std::thread late([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        QTcpServer s;
        listens = s.listen(QHostAddress::LocalHost, port);
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
    });
    const bool found = tm_launch::wait_until_listening(port, 5000);
    late.join();
    CHECK(listens);
    CHECK(found);
}

TEST_CASE("what closing the window does", "[exit]") {
    using st = server_usage::state;
    const auto decide = [](st s, int consoles, int others, close_preference p) {
        server_usage u;
        u.st = s;
        for (int i = 0; i < consoles; ++i) u.consoles << QStringLiteral("console");
        u.others = others;
        return tm_ui::decide_on_close(u, p);
    };
    for (const auto p : {close_preference::ask, close_preference::keep, close_preference::disconnect}) {
        CHECK(decide(st::not_running, 0, 0, p) == close_decision::end_all);
        CHECK(decide(st::no_answer, 0, 0, p) == close_decision::leave_running);
        CHECK(decide(st::known, 0, 0, p) == close_decision::end_all);
        CHECK(decide(st::known, 0, 1, p) == close_decision::leave_running);
    }
    CHECK(decide(st::known, 1, 0, close_preference::ask) == close_decision::ask);
    CHECK(decide(st::known, 1, 0, close_preference::keep) == close_decision::leave_running);
    CHECK(decide(st::known, 1, 0, close_preference::disconnect) == close_decision::end_all);
    // never cuts off the debugger without asking
    CHECK(decide(st::known, 1, 1, close_preference::disconnect) == close_decision::ask);
}
