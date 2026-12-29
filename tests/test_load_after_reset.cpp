#include "fake_dex.h"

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

using namespace fake;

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

TEST_CASE("a reset as soon as the session is ready is not followed by another command", "[load_after_reset]") {
    ensure_app();
    fake_dex       console;
    target_session session;
    target_record  r;
    r.name = "PS3";
    r.host = "127.0.0.1";
    r.port = console.port;
    r.type = core::target_type::cfw_dex;
    r.file_server_dir = "/tmp";
    r.timeouts.reconnect_ms = 100;
    session.set_target(r);
    // opentm_cli does it this way
    bool sent = false;
    QObject::connect(&session, &target_session::session_ready, &session, [&] {
        if (std::exchange(sent, true)) return;
        load_options o;
        o.reset_target = true;
        session.load_executable("/app_home/a.self", o);
    });
    session.connect_to_target();
    CHECK(wait_for([&] { return console.loads > 0; }, 9000));
    CHECK(console.resets == 1);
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
