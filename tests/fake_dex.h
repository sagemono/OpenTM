#pragma once

#include <catch2/catch_test_macros.hpp>

#include <tm_core/dbgshl_cmd.h>
#include <tm_core/dcmp_codec.h>
#include <tm_core/deci3_codec.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace fake {

namespace core = opentm::tm_core;

inline void put(std::vector<std::byte>& v, std::uint64_t x, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) v.push_back(static_cast<std::byte>((x >> (8 * i)) & 0xff));
}

inline std::uint32_t get(const std::vector<std::byte>& v, std::size_t at, int bytes) {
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
    bool answers_load  = false;
    bool program_runs  = false;    // from the load on
    std::vector<std::byte> last_load;
    int  commands = 0;             // to the communications processor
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
        } else if (cmd == 4 && answers_load) {
            last_load = p;
            program_runs = true;
        } else if ((cmd & 0x7fffffffu) == 0x102 && answers_load) {
            if (program_runs) put(data, 0x1000500, 4);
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

    void prints(int channel, const std::string& text) {
        std::vector<std::byte> p;
        put(p, 0, 4);
        put(p, 0x1000500, 4);
        for (char c : text) p.push_back(static_cast<std::byte>(c));
        send(core::deci3_direction::target_to_host, 0x0300, 0x02000080u | (static_cast<std::uint32_t>(channel) << 16), p);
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
            ++commands;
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
                // like the real one: confirmed, but dropped if another command follows at once
                QTimer::singleShot(30, sock, [this, n = commands] { if (n == commands) restart(); });
            }
        }
    }
};

inline bool wait_for(const std::function<bool()>& done, int ms) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    return done();
}

} // namespace fake
