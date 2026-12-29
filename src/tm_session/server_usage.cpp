#include "server_usage.h"

#include "rpc_client.h"

#include <tm_core/target_type.h>
#include <tm_core/tcp_connection.h>

#include <QEventLoop>
#include <QJsonArray>
#include <QTimer>

#include <algorithm>

namespace opentm::tm_ui {

server_usage ask_server_usage(const session_backend& b, int own_clients, int timeout_ms) {
    server_usage u;
    if (b.k == session_backend::kind::in_process) return u;

    rpc_client rpc;
    const bool ok = (b.k == session_backend::kind::remote_local) ? rpc.connect_local(b.local_name, timeout_ms) : rpc.connect_tcp(b.host, b.port, timeout_ms);
    if (!ok) return u;

    u.st = server_usage::state::no_answer;
    QEventLoop loop;
    bool have_status = false;
    rpc.call(QStringLiteral("server.status"), {}, [&](bool called, const QJsonObject& r, const QString&) {
        have_status = called;
        // not counting this question and the tray that owns the server
        u.others = std::max(0, r.value(QStringLiteral("clients")).toInt() - 1 - own_clients - (r.value(QStringLiteral("has_owner")).toBool() ? 1 : 0));
    });
    rpc.call(QStringLiteral("target.list"), {}, [&](bool called, const QJsonObject& r, const QString&) {
        using state = opentm::tm_core::tcp_connection::state;
        for (const auto& v : r.value(QStringLiteral("targets")).toArray()) {
            const auto o  = v.toObject();
            const auto st = static_cast<state>(o.value(QStringLiteral("state")).toInt());
            // on the way up counts too, as a console that restarts is
            if (st == state::disconnected || st == state::error_state) continue;
            u.consoles << o.value(QStringLiteral("name")).toString(o.value(QStringLiteral("host")).toString());
            const auto type = opentm::tm_core::target_type_from_string(o.value(QStringLiteral("type")).toString().toStdString());
            if (!type) continue;
            target_record r;
            r.id   = o.value(QStringLiteral("target")).toString();
            r.name = o.value(QStringLiteral("name")).toString();
            r.host = o.value(QStringLiteral("host")).toString();
            r.port = static_cast<quint16>(o.value(QStringLiteral("port")).toInt());
            r.type = *type;
            u.open << r;
        }
        if (called && have_status) u.st = server_usage::state::known;
        loop.quit();
    });
    QObject::connect(&rpc, &rpc_client::disconnected, &loop, &QEventLoop::quit);
    QTimer::singleShot(timeout_ms, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    return u;
}

close_decision decide_on_close(const server_usage& u, close_preference p) {
    switch (u.st) {
    case server_usage::state::not_running: return close_decision::end_all;
    case server_usage::state::no_answer:   return close_decision::leave_running;   // it may still hold a console
    case server_usage::state::known:       break;
    }
    if (u.consoles.isEmpty()) return u.others == 0 ? close_decision::end_all : close_decision::leave_running;
    switch (p) {
    case close_preference::keep:       return close_decision::leave_running;
    case close_preference::disconnect: return u.others == 0 ? close_decision::end_all : close_decision::ask;   // it would cut them off
    case close_preference::ask:        break;
    }
    return close_decision::ask;
}

} // namespace opentm::tm_ui
