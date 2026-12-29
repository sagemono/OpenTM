#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <tm_core/dbgshl_cmd.h>
#include <tm_core/dcmp_codec.h>
#include <tm_core/deci3_codec.h>
#include <tm_session/target_session.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <functional>

namespace core = opentm::tm_core;
using opentm::tm_ui::debug_controller;
using opentm::tm_ui::load_options;
using opentm::tm_ui::target_record;
using opentm::tm_ui::target_session;

namespace {

void put(std::vector<std::byte>& v, std::uint64_t x, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) v.push_back(static_cast<std::byte>((x >> (8 * i)) & 0xff));
}

std::uint32_t get(const std::vector<std::byte>& v, std::size_t at, int bytes) {
    std::uint32_t x = 0;
    for (int i = 0; i < bytes; ++i) x = (x << 8) | std::to_integer<std::uint8_t>(v.at(at + i));
    return x;
}

// A DEX console: one connection, which a reset closes. It takes no new one until it has restarted.
struct fake_dex {
    QTcpServer  server;
    QTcpSocket* sock = nullptr;
    quint16     port = 0;
    std::vector<std::byte> rx;
    std::uint32_t reset_cmd = 0, reset_bytes = 0, boot_value = 0;
    int  connections = 0, resets = 0, loads = 0;
    int  loads_before_reset = 0;
    int  attaches = 0;
    std::uint32_t trap_at = 0;              // a breakpoint; the program keeps it when the connection ends
    std::uint32_t written_at = 0, written = 0;
    std::vector<std::uint32_t> watch_off;
    std::vector<std::uint64_t> reads;
    int  down_ms = 600;
    bool agent_first = false;      // the agent is up before the session is
    bool says_shutdown = false;
    bool agent_is_up   = false;
    int  silent = 0;               // so many connections are taken without an answer

    fake_dex() {
        REQUIRE(server.listen(QHostAddress::LocalHost));
        port = server.serverPort();
        QObject::connect(&server, &QTcpServer::newConnection, [this] {
            sock = server.nextPendingConnection();
            ++connections;
            rx.clear();
            agent_is_up = false;
            if (resets && silent > 0) { --silent; return; }
            QObject::connect(sock, &QTcpSocket::readyRead, [this, s = sock] { if (s == sock) take(); });
        });
    }

    void send(core::deci3_direction d, std::uint16_t category, std::uint32_t session_b, std::vector<std::byte> payload) {
        core::deci3_frame f;
        f.direction = d;
        f.category  = category;
        f.session_b = session_b;
        f.payload   = std::move(payload);
        std::vector<std::byte> out;
        core::encode_frame(f, out);
        sock->write(reinterpret_cast<const char*>(out.data()), static_cast<qint64>(out.size()));
        sock->flush();
    }

    void agent_up() {
        if (!sock || std::exchange(agent_is_up, true)) return;   // down again already
        namespace n = core::dbgshl::notify;
        std::vector<std::byte> p(n::event_offset + 16);
        const auto at = [&p](std::size_t o, std::uint32_t x) {
            for (int i = 0; i < 4; ++i) p[o + i] = static_cast<std::byte>(x >> (24 - 8 * i));
        };
        at(0, n::ucmd);
        at(n::source_offset, n::source_agent);
        at(n::event_offset, n::event_agent_up);
        send(core::deci3_direction::target_to_host, 0x0200, 0x02100000, p);
    }

    // enough of the debug agent for breakpoints; it only clears those of its own connection
    void debug_agent(const std::vector<std::byte>& p) {
        const auto cmd = get(p, 0, 4);
        std::vector<std::byte> data;
        if (cmd == 0x300) {
            const auto address = get(p, 20, 4);
            put(data, 0, 4);
            put(data, address, 4);
            for (std::uint32_t at = address; at < address + 0x100; at += 4) put(data, at == trap_at ? 0x7fe00008u : 0xfbe1fff8u, 4);
        } else if (cmd == 0x502) {
            trap_at = get(p, 20, 4);
        } else if (cmd == 0x301) {
            written_at = get(p, 20, 4);
            written    = get(p, static_cast<std::size_t>(p.size()) - 5, 4);
            if (written_at == trap_at) trap_at = 0;
        } else if (cmd != 0x20000a) {
            return;
        }
        std::vector<std::byte> reply;
        put(reply, cmd | 0x80000000u, 4);
        put(reply, get(p, 4, 4), 4);
        put(reply, static_cast<std::uint32_t>(data.size()), 4);
        put(reply, get(p, 12, 4), 4);
        put(reply, 0, 4);
        reply.insert(reply.end(), data.begin(), data.end());
        put(reply, 0, 1);
        send(core::deci3_direction::target_to_host, 0x0200, 0x02100000, reply);
    }

    void restart() {
        ++resets;
        loads_before_reset = loads;
        if (says_shutdown) {
            send(core::deci3_direction::target_to_manager, 0x0001, 0, {std::byte{core::dcmp::type::status}, std::byte{core::dcmp::status_code::system_shutdown}, std::byte{0}, std::byte{0}});
        }
        server.close();
        auto* s = std::exchange(sock, nullptr);
        s->disconnectFromHost();
        QTimer::singleShot(down_ms, &server, [this] { REQUIRE(server.listen(QHostAddress::LocalHost, port)); });
    }

    void take() {
        const auto all = sock->readAll();
        const auto* b = reinterpret_cast<const std::byte*>(all.constData());
        rx.insert(rx.end(), b, b + all.size());
        while (sock) {
            auto r = core::decode_frame(rx);
            if (!r.frame) return;
            rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(r.consumed));
            const auto& p = r.frame->payload;
            if (r.frame->category == 0x0200 && get(p, 0, 4) == 4) ++loads;
            if (r.frame->category == 0x0200 && get(p, 0, 4) == 2) ++attaches;
            if (r.frame->category == 0x0200) debug_agent(p);
            if (r.frame->category == 0x0200 && get(p, 0, 4) == 0x20000a && (get(p, 20, 4) & 7) == 4) watch_off.push_back(get(p, 20, 4) & ~7u);
            if (r.frame->category == 0x0200 && get(p, 0, 4) == 0x300) reads.push_back((static_cast<std::uint64_t>(get(p, 16, 4)) << 32) | get(p, 20, 4));
            if (r.frame->category != 0x0020) continue;
            const auto cmd = get(p, 4, 2);
            if (cmd == 0x0102 && agent_first) agent_up();
            std::vector<std::byte> reply;
            put(reply, 0x0021, 2);
            put(reply, 22, 2);
            put(reply, cmd + 1, 2);
            put(reply, 0, 16);
            send(core::deci3_direction::target_to_manager, 0x0020, 0x00ff0000, reply);
            if (cmd == 0x3100 && !agent_first) QTimer::singleShot(50, sock, [this] { agent_up(); });
            if (cmd == 0x3002) boot_value = get(p, 8 + 16 + 4, 4);
            if (cmd == 0x2006 || cmd == 0x200a || cmd == 0x2106 || cmd == 0x210a) {
                reset_cmd   = cmd;
                reset_bytes = static_cast<std::uint32_t>(p.size()) - 8;
                restart();
            }
        }
    }
};

bool wait_for(const std::function<bool()>& done, int ms) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    return done();
}

struct fixture {
    fake_dex       console;
    target_session session;
    QStringList    log;

    explicit fixture(int reconnect_ms = 100) {
        QObject::connect(&session, &target_session::log_message, [this](const QString& l) { log << l; });
        target_record r;
        r.name = QStringLiteral("PS3");
        r.host = QStringLiteral("127.0.0.1");
        r.port = console.port;
        r.type = core::target_type::cfw_dex;
        r.file_server_dir = QStringLiteral("/tmp");
        r.timeouts.reconnect_ms = reconnect_ms;
        session.set_target(r);
        session.connect_to_target();
        REQUIRE(wait_for([this] { return session.is_session_ready(); }, 2000));
        wait_for([] { return false; }, 100);
    }

    void load_with_reset() {
        load_options o;
        o.reset_target = true;
        session.load_executable(QStringLiteral("/app_home/a.self"), o);
    }
};

void ensure_app() {
    if (QCoreApplication::instance()) return;
    static int   argc = 1;
    static char  name[] = "tm_core_tests";
    static char* argv[] = {name, nullptr};
    new QCoreApplication(argc, argv);
}

} // namespace

TEST_CASE("a load with a reset runs once the console is back", "[load_after_reset]") {
    ensure_app();
    fixture f;
    SECTION("agent up after the session") {}
    SECTION("agent up before the session") { f.console.agent_first = true; }
    SECTION("the console reports its shutdown") { f.console.says_shutdown = true; }
    SECTION("the console takes a connection too early and stays silent") { f.console.silent = 1; }
    f.load_with_reset();
    wait_for([&] { return f.console.loads > 0; }, 9000);
    INFO(f.log.join(QLatin1Char('\n')).toStdString());
    CHECK(f.console.resets == 1);
    CHECK(f.console.loads_before_reset == 0);
    CHECK(f.console.loads == 1);
    CHECK(f.session.is_session_ready());
}

TEST_CASE("an agent that reports in before the reset does not start the load", "[load_after_reset]") {
    ensure_app();
    fixture f;
    f.console.agent_is_up = false;
    f.load_with_reset();
    f.console.agent_up();   // still from before the reset
    CHECK(wait_for([&] { return f.console.loads > 0 && f.console.connections == 2; }, 6000));
    INFO(f.log.join(QLatin1Char('\n')).toStdString());
    CHECK(f.console.resets == 1);
    CHECK(f.console.loads_before_reset == 0);
    CHECK(f.console.loads == 1);
}

TEST_CASE("a reset does not wait for the usual reconnect time", "[load_after_reset]") {
    ensure_app();
    fixture f(core::target_timeouts{}.reconnect_ms);
    f.load_with_reset();
    CHECK(wait_for([&] { return f.console.loads > 0; }, 6000));
}

TEST_CASE("a lost connection is not chased after a shutdown or a disconnect", "[load_after_reset]") {
    ensure_app();
    fixture f;
    SECTION("shut down on the console") {
        f.console.says_shutdown = true;
        f.console.restart();
    }
    SECTION("disconnected here") { f.session.disconnect_from_target(); }
    wait_for([] { return false; }, 1500);
    CHECK(f.console.connections == 1);
    CHECK_FALSE(f.session.is_reconnecting());
}

TEST_CASE("a lost connection comes back after failed attempts", "[load_after_reset]") {
    ensure_app();
    fixture f;
    f.console.restart();
    CHECK(wait_for([&] { return f.console.connections == 2 && f.session.is_session_ready(); }, 5000));
    CHECK(f.console.loads == 0);
}

TEST_CASE("a load resets the way it was told to, or as set for the target", "[load_after_reset]") {
    ensure_app();
    fixture f;
    f.console.down_ms = 50;
    auto r = f.session.target();
    r.reset_kind = target_record::reset_full_hard;
    r.reset_mode = target_record::reset_ssm_mode;
    f.session.set_target(r);
    load_options o;
    o.reset_target = true;
    SECTION("as set") {
        f.session.load_executable(QStringLiteral("/app_home/a.self"), o);
        REQUIRE(wait_for([&] { return f.console.loads == 1; }, 5000));
        CHECK(f.console.reset_cmd == 0x2006);
        CHECK(f.console.boot_value == 0x11);
    }
    SECTION("its own choice") {
        o.reset_kind = target_record::reset_quick_soft;
        o.reset_mode = target_record::reset_debug_mode;
        f.session.load_executable(QStringLiteral("/app_home/a.self"), o);
        REQUIRE(wait_for([&] { return f.console.loads == 1; }, 5000));
        CHECK(f.console.reset_cmd == 0x210a);
        CHECK(f.console.boot_value == 0x10);
    }
    SECTION("not into Release Mode, where nothing can be loaded") {
        o.reset_mode = target_record::reset_release_mode;
        f.session.load_executable(QStringLiteral("/app_home/a.self"), o);
        wait_for([] { return false; }, 300);
        CHECK(f.console.resets == 0);
        CHECK(f.console.loads == 0);
    }
}

TEST_CASE("each type of reset has its command, into any mode", "[load_after_reset]") {
    ensure_app();
    // as the original target manager sends them
    struct { int kind; std::uint32_t cmd, bytes; } kinds[] = {
        {target_record::reset_quick_soft, 0x210a, 16},
        {target_record::reset_quick_hard, 0x2106, 16},
        {target_record::reset_full_soft,  0x200a, 0},
        {target_record::reset_full_hard,  0x2006, 0},
    };
    struct { int mode; std::uint32_t value; } modes[] = {
        {target_record::reset_debug_mode, 0x10}, {target_record::reset_ssm_mode, 0x11}, {target_record::reset_release_mode, 0x01},
    };
    for (const auto& k : kinds) {
        for (const auto& m : modes) {
            fixture f;
            f.console.down_ms = 50;
            auto r = f.session.target();
            r.reset_kind = k.kind;
            r.reset_mode = m.mode;
            f.session.set_target(r);
            f.session.reset_current();
            REQUIRE(wait_for([&] { return f.console.connections == 2 && f.session.is_session_ready(); }, 3000));
            CHECK(f.console.resets == 1);
            CHECK(f.console.reset_cmd == k.cmd);
            CHECK(f.console.reset_bytes == k.bytes);
            CHECK(f.console.boot_value == m.value);
        }
    }
}

TEST_CASE("a process is attached again after a lost connection, also with the same id", "[load_after_reset]") {
    ensure_app();
    fixture f;
    f.console.down_ms = 50;
    f.session.debug_set_process(0x1000500);
    REQUIRE(wait_for([&] { return f.console.attaches == 1; }, 2000));
    f.session.debug_set_process(0x1000500);
    f.session.debug_set_breakpoint(0x13b38);
    f.session.debug_set_watchpoint(0x20008, 6);
    wait_for([] { return false; }, 200);
    CHECK(f.console.attaches == 1);
    CHECK(f.console.trap_at == 0x13b38);

    f.console.restart();
    REQUIRE(wait_for([&] { return f.console.connections == 2 && f.session.is_session_ready(); }, 5000));
    f.session.debug_set_process(0x1000500);
    CHECK(wait_for([&] { return f.console.attaches == 2; }, 2000));
    // the program would stop there for good, and nobody else knows what was there
    wait_for([] { return false; }, 200);
    CHECK(f.console.written_at == 0x13b38);
    CHECK(f.console.written == 0xfbe1fff8u);
    CHECK(f.console.trap_at == 0);
    CHECK(f.console.watch_off == std::vector<std::uint32_t>{0x20008});
}

TEST_CASE("nothing is written to another program that got the same process id", "[load_after_reset]") {
    ensure_app();
    fixture f;
    f.console.down_ms = 50;
    f.session.debug_set_process(0x1000500);
    f.session.debug_set_breakpoint(0x13b38);
    REQUIRE(wait_for([&] { return f.console.trap_at != 0; }, 2000));
    wait_for([] { return false; }, 100);
    f.console.trap_at = 0;   // loaded anew
    f.console.restart();
    REQUIRE(wait_for([&] { return f.console.connections == 2 && f.session.is_session_ready(); }, 5000));

    f.session.debug_set_process(0x1000500);
    // set again right away: that one has to stay
    const bool again = GENERATE(false, true);
    if (again) f.session.debug_set_breakpoint(0x13b38);
    wait_for([] { return false; }, 300);
    CHECK(f.console.written_at == 0);
    CHECK(f.console.trap_at == (again ? 0x13b38u : 0u));
}

TEST_CASE("a memory window ends with the address space", "[load_after_reset]") {
    ensure_app();
    fixture f;
    f.session.debug_set_process(0x1000500);
    // a slow computer needs its time for the 4096 reads of the last window
    const auto reads = [&](std::uint64_t address, std::uint32_t length, std::size_t expected) {
        f.console.reads.clear();
        f.session.debug_read_memory(address, length);
        wait_for([&] { return f.console.reads.size() >= expected; }, 5000);
        wait_for([] { return false; }, 100);   // and no more than that
        return f.console.reads;
    };
    CHECK(reads(0xfffffffffffffe00u, 0x200, 2) == std::vector<std::uint64_t>{0xfffffffffffffe00u, 0xffffffffffffff00u});
    CHECK(reads(0xfffffffffffffffcu, 0x200, 1) == std::vector<std::uint64_t>{0xffffffffffffff00u});
    CHECK(reads(0xffffffffffffffffu, 0xffffffffu, 1) == std::vector<std::uint64_t>{0xffffffffffffff00u});
    CHECK(reads(0x13337, 0x100, 2) == std::vector<std::uint64_t>{0x13300, 0x13400});
    const std::size_t most = debug_controller::max_read / debug_controller::memory_chunk;
    CHECK(reads(0x10000, 0xffffffffu, most).size() == most);
}
