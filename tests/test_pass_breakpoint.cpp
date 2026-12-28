#include <catch2/catch_test_macros.hpp>

#include <tm_core/dbgshl_cmd.h>
#include <tm_core/tcp_connection.h>
#include <tm_session/debug_controller.h>
#include <tm_session/session_controller.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>

#include <functional>
#include <map>
#include <set>

namespace core = opentm::tm_core;
namespace cmd  = opentm::tm_core::dbgshl::cmd;
using opentm::tm_ui::debug_controller;
using opentm::tm_ui::session_controller;

namespace {

void put(std::vector<std::byte>& v, std::uint64_t x, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) v.push_back(static_cast<std::byte>((x >> (8 * i)) & 0xff));
}

std::uint64_t get(const std::vector<std::byte>& v, std::size_t at, int bytes) {
    std::uint64_t x = 0;
    for (int i = 0; i < bytes; ++i) x = (x << 8) | std::to_integer<std::uint8_t>(v.at(at + i));
    return x;
}

constexpr std::uint32_t nop = 0x60000000, blr = 0x4e800020, bctr = 0x4e800420, trap = 0x7fe00008;

// Runs threads the way the console does: a breakpoint stops a thread before the
// instruction, also when the thread is continued from right there. Reading memory
// gives a trap where a breakpoint is.
struct fake_console {
    QTcpServer  server;
    QTcpSocket* sock = nullptr;
    std::map<std::uint64_t, std::uint32_t> code;      // what is not in here is a nop
    std::map<std::uint64_t, std::uint64_t> pc;        // by thread
    std::map<std::uint64_t, std::uint64_t> goes;      // where branches that are taken go
    std::set<std::uint64_t> breakpoints, waits;       // waits: needs another thread to run
    std::uint64_t watch = 0, touches = 0;             // the instruction at `touches` hits the watchpoint
    std::uint64_t lr = 0, ctr = 0;
    std::uint64_t end = 0x20000;                      // running past it means running on
    std::vector<std::size_t> continued;               // how many threads each time
    std::vector<std::byte> rx;

    void send(std::uint32_t command, std::uint32_t id, const std::vector<std::byte>& payload, std::uint32_t result = 0) {
        core::deci3_frame f;
        f.direction = core::deci3_direction::target_to_host;
        f.category  = 0x0200;
        f.session_b = 0x02100000;
        for (std::uint32_t x : {command, id, static_cast<std::uint32_t>(payload.size()), 0x01010200u, result}) put(f.payload, x, 4);
        f.payload.insert(f.payload.end(), payload.begin(), payload.end());
        f.payload.push_back(std::byte{0});
        std::vector<std::byte> out;
        core::encode_frame(f, out);
        sock->write(reinterpret_cast<const char*>(out.data()), static_cast<qint64>(out.size()));
    }

    void stop(std::uint64_t thread, std::uint32_t reason) {
        std::vector<std::byte> b;
        put(b, reason, 4); put(b, thread, 8); put(b, 0, 4); put(b, pc[thread], 8); put(b, 0xd0100000, 8);
        send(cmd::stop_event, 0, b);
    }

    void run(std::uint64_t thread, bool alone) {
        int left = 100000;   // a program that got away would never end
        for (auto& at = pc[thread]; at < end && left-- > 0;) {
            if (breakpoints.contains(at)) return stop(thread, core::dbgp::stop_reason_breakpoint);
            if (watch != 0 && at == touches) return stop(thread, core::dbgp::stop_reason_watchpoint);
            if (alone && waits.contains(at)) return;
            const auto to = goes.find(at);
            at = to != goes.end() ? to->second : at + 4;
        }
    }

    void on_request(const std::vector<std::byte>& p) {
        const auto command = static_cast<std::uint32_t>(get(p, 0, 4)) | 0x80000000u;
        const auto id      = static_cast<std::uint32_t>(get(p, 4, 4));
        const std::vector<std::byte> body(p.begin() + 16, p.end() - 1);
        std::vector<std::byte> reply;
        switch (command) {
        case cmd::read_memory: {
            const auto base = get(body, 0, 8);
            put(reply, base, 8);
            for (std::uint64_t a = base; a < base + get(body, 8, 8); a += 4) put(reply, breakpoints.contains(a) ? trap : code.contains(a) ? code[a] : nop, 4);
            return send(command, id, reply);
        }
        case cmd::read_ppu_registers:
            put(reply, get(body, 0, 8), 8);
            for (std::uint32_t x : {0u, 0u, 0u, 0u, 0x000f000fu, 0u, 0u}) put(reply, x, 4);
            put(reply, pc[get(body, 0, 8)], 8); put(reply, 0, 4); put(reply, lr, 8); put(reply, ctr, 8);
            return send(command, id, reply);
        case cmd::set_ppu_breakpoint:
        case cmd::step_ppu_thread:
            return send(command, id, reply, breakpoints.insert(get(body, 0, 8)).second ? 0 : 0xffffffffu);
        case cmd::clear_ppu_breakpoint:
            return send(command, id, reply, breakpoints.erase(get(body, 0, 8)) != 0 ? 0 : 0x80010005u);
        case cmd::set_data_watchpoint:
            watch = body.back() == std::byte{core::dbgp::watch_off} ? 0 : 1;
            return send(command, id, reply);
        case cmd::continue_ppu_thread:
            send(command, id, reply);
            continued.push_back(body.size() / 8);
            for (std::size_t i = 0; i < body.size(); i += 8) run(get(body, i, 8), body.size() == 8);
            return;
        default:
            return send(command, id, reply);
        }
    }

    void read() {
        const auto got = sock->readAll();
        const auto* d  = reinterpret_cast<const std::byte*>(got.constData());
        rx.insert(rx.end(), d, d + got.size());
        for (auto r = core::decode_frame(rx); r.frame; r = core::decode_frame(rx)) {
            const auto payload = r.frame->payload;
            rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(r.consumed));
            on_request(payload);
        }
    }
};

struct bench {
    int argc = 1;
    char name[6] = "tests";
    char* argv[2] = {name, nullptr};
    std::unique_ptr<QCoreApplication> app{QCoreApplication::instance() ? nullptr : new QCoreApplication(argc, argv)};
    fake_console         ps3;
    core::tcp_connection conn;
    session_controller   session{nullptr};
    debug_controller     dbg{&conn, &session};
    std::vector<std::pair<quint64, quint64>> stops;

    static constexpr quint64 main = 0x1000099, other = 0x100009a;

    bench() {
        REQUIRE(ps3.server.listen(QHostAddress::LocalHost));
        QObject::connect(&conn, &core::tcp_connection::frame_received, &dbg, &debug_controller::on_frame_received);
        QObject::connect(&dbg, &debug_controller::thread_stopped, [this](quint64 t, quint64 a, quint32) { stops.emplace_back(t, a); });
        conn.set_single_socket(true);
        conn.connect_to_target(QHostAddress::LocalHost, ps3.server.serverPort());
        REQUIRE(until([&] { return ps3.server.hasPendingConnections(); }));
        ps3.sock = ps3.server.nextPendingConnection();
        QObject::connect(ps3.sock, &QTcpSocket::readyRead, [this] { ps3.read(); });
        ps3.sock->write(QByteArray(6, '\0'));
        REQUIRE(until([&] { return conn.current_state() == core::tcp_connection::state::ready; }));
    }

    static bool until(const std::function<bool()>& f, int ms = 3000) {
        QElapsedTimer t;
        t.start();
        while (!f() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 5);
        return f();
    }
    void settle() { until([] { return false; }, 60); }

    // stands at a breakpoint that is set, like after a stop there
    void at_breakpoint(quint64 address, quint64 thread = main) {
        dbg.set_breakpoint(address);
        settle();
        ps3.pc[thread] = address;
        ps3.stop(thread, core::dbgp::stop_reason_breakpoint);
        settle();
        stops.clear();
    }
    bool stopped_once_at(quint64 address, quint64 thread = main) {
        settle();
        return stops == std::vector<std::pair<quint64, quint64>>{{thread, address}} && !dbg.is_running();
    }
};

} // namespace

TEST_CASE("going on from a breakpoint gets past it and keeps it", "[debug_controller]") {
    bench b;
    using set = std::set<std::uint64_t>;
    b.at_breakpoint(0x1000);

    SECTION("a step moves by one instruction") {
        b.dbg.step_to(b.main, 0x1004);
        CHECK(b.stopped_once_at(0x1004));
        CHECK(b.ps3.breakpoints == set{0x1000});
        b.dbg.step_to(b.main, 0x1008);
        b.settle();
        CHECK(b.stops.back().second == 0x1008);
        CHECK(b.ps3.breakpoints == set{0x1000});
    }
    SECTION("a resume runs on") {
        b.dbg.resume({b.main});
        b.settle();
        CHECK(b.stops.empty());
        CHECK(b.dbg.is_running());
        CHECK(b.ps3.pc[b.main] == b.ps3.end);
        CHECK(b.ps3.breakpoints == set{0x1000});
    }
    SECTION("a resume in a loop stops there again, one round later") {
        b.ps3.goes[0x1010] = 0x1000;
        b.dbg.resume({b.main});
        CHECK(b.stopped_once_at(0x1000));
        CHECK(b.ps3.continued.size() == 2);
    }
    SECTION("the next instruction has a breakpoint, too") {
        b.dbg.set_breakpoint(0x1004);
        b.settle();
        SECTION("resume") { b.dbg.resume({b.main}); }
        SECTION("step") { b.dbg.step_to(b.main, 0x1004); }
        CHECK(b.stopped_once_at(0x1004));
        CHECK(b.ps3.breakpoints == set{0x1000, 0x1004});
    }
    SECTION("stepping over a call keeps the breakpoint on during the call") {
        b.ps3.code[0x1000] = 0x48001001;   // bl 0x2000
        b.ps3.goes = {{0x1000, 0x2000}, {0x2008, 0x1004}};
        SECTION("and it comes back") {
            b.dbg.step_to(b.main, 0x1004);
            CHECK(b.stopped_once_at(0x1004));
        }
        SECTION("and it calls itself") {
            b.ps3.goes[0x2004] = 0x1000;
            b.dbg.step_to(b.main, 0x1004);
            CHECK(b.stopped_once_at(0x1000));
        }
        CHECK(b.ps3.breakpoints == set{0x1000});
    }
    SECTION("a conditional branch") {
        b.ps3.code[0x1000] = 0x41820020;   // beq 0x1020
        SECTION("taken") { b.ps3.goes[0x1000] = 0x1020; }
        SECTION("not taken") {}
        b.dbg.resume({b.main});
        b.settle();
        CHECK(b.stops.empty());
        CHECK(b.ps3.pc[b.main] == b.ps3.end);
        CHECK(b.ps3.breakpoints == set{0x1000});
    }
    SECTION("a branch through a register") {
        SECTION("lr") { b.ps3.code[0x1000] = blr; b.ps3.lr = 0x3000; b.ps3.ctr = 0x5000; }
        SECTION("ctr") { b.ps3.code[0x1000] = bctr; b.ps3.ctr = 0x3000; b.ps3.lr = 0x5000; }
        b.ps3.goes[0x1000] = 0x3000;
        b.dbg.resume({b.main});
        b.settle();
        CHECK(b.stops.empty());
        CHECK(b.ps3.pc[b.main] == b.ps3.end);
        CHECK(b.ps3.breakpoints == set{0x1000});
    }
    SECTION("reading memory shows the instruction and not the trap") {
        QByteArray seen;
        QObject::connect(&b.dbg, &debug_controller::memory_ready, [&](quint64, QByteArray d) { seen = d; });
        b.ps3.code[0x1004] = blr;
        b.dbg.set_breakpoint(0x1004);
        b.settle();
        b.dbg.read_memory(0xffe, 0x10);
        b.settle();
        CHECK(seen.toHex() == "0000" "60000000" "4e800020" "60000000" "6000");
        b.dbg.clear_breakpoint(0x1004);
        b.ps3.code[0x1004] = trap;   // one that belongs to the program
        b.settle();
        b.dbg.read_memory(0x1004, 4);
        b.settle();
        CHECK(seen.toHex() == "7fe00008");
    }
    SECTION("a branch to itself stays, and is reported") {
        b.ps3.code[0x1000] = 0x48000000;
        b.ps3.goes[0x1000] = 0x1000;
        b.dbg.step_to(b.main, 0x1000);
        CHECK(b.stopped_once_at(0x1000));
        CHECK(b.ps3.breakpoints == set{0x1000});
    }
    SECTION("two threads stand at breakpoints") {
        b.at_breakpoint(0x1800, b.other);
        b.dbg.resume({b.main, b.other});
        b.settle();
        // main runs into the other one's breakpoint, which is a real stop
        CHECK(b.ps3.pc[b.other] == b.ps3.end);
        REQUIRE(b.stops.size() == 1);
        CHECK(b.stops[0] == std::pair<quint64, quint64>{b.main, 0x1800});
        CHECK(b.ps3.breakpoints == set{0x1000, 0x1800});
    }
    SECTION("an instruction that waits for another thread") {
        b.ps3.pc[b.other] = 0x4000;
        b.ps3.waits = {0x1000};
        b.dbg.resume({b.main, b.other});
        CHECK(b.until([&] { return b.ps3.pc[b.main] == b.ps3.end; }));
        b.settle();
        CHECK(b.stops.empty());
        CHECK(b.ps3.breakpoints == set{0x1000});
    }
    SECTION("halting before it got anywhere puts everything back") {
        b.ps3.waits = {0x1000};
        b.dbg.resume({b.main});
        b.settle();
        CHECK(b.ps3.breakpoints == set{0x1004});
        b.dbg.halt({b.main});
        b.settle();
        CHECK_FALSE(b.dbg.is_running());
        CHECK(b.ps3.breakpoints == set{0x1000});
    }
    SECTION("removing it meanwhile does not bring it back") {
        b.ps3.waits = {0x1000};
        b.dbg.resume({b.main});
        b.settle();
        b.dbg.clear_breakpoint(0x1000);
        b.dbg.halt({b.main});
        b.settle();
        CHECK(b.ps3.breakpoints.empty());
        CHECK(b.dbg.breakpoints().isEmpty());
    }
    SECTION("detaching removes it and resumes right away") {
        b.dbg.clear_breakpoint(0x1000);
        b.dbg.resume({b.main});
        b.settle();
        CHECK(b.ps3.continued.size() == 1);
        CHECK(b.ps3.pc[b.main] == b.ps3.end);
        CHECK(b.ps3.breakpoints.empty());
    }
}

TEST_CASE("going on from the watchpoint gets past it and keeps it", "[debug_controller]") {
    bench b;
    b.dbg.set_watchpoint(0x9000, core::dbgp::watch_write);
    b.ps3.touches = 0x1010;
    b.ps3.pc[b.main] = 0x1000;
    b.settle();
    b.dbg.resume({b.main});
    REQUIRE(b.stopped_once_at(0x1010));
    b.stops.clear();

    SECTION("resume") {
        b.dbg.resume({b.main});
        b.settle();
        CHECK(b.stops.empty());
        CHECK(b.ps3.pc[b.main] == b.ps3.end);
    }
    SECTION("step") {
        b.dbg.step_to(b.main, 0x1014);
        CHECK(b.stopped_once_at(0x1014));
    }
    SECTION("resume with a breakpoint at the same place") {
        b.dbg.set_breakpoint(0x1010);
        b.settle();
        b.dbg.resume({b.main});
        b.settle();
        CHECK(b.stops.empty());
        CHECK(b.ps3.pc[b.main] == b.ps3.end);
        CHECK(b.ps3.breakpoints == std::set<std::uint64_t>{0x1010});
    }
    CHECK(b.ps3.watch != 0);
}
