#pragma once

#include "session_factory.h"
#include "target_record.h"

#include <QList>
#include <QStringList>

namespace opentm::tm_ui {

// Who needs the session server, asked before the window that uses it closes.
struct server_usage {
    enum class state { not_running, no_answer, known };

    state       st = state::not_running;
    QStringList consoles;     // names of those with a connection, whoever opened it
    QList<target_record> open;   // the same ones: id, name, address and type
    int         others = 0;   // programs apart from this one and the tray
};

// own_clients: how many connections to the server this program holds.
// Waits for the answer and keeps handling events, except input, meanwhile.
server_usage ask_server_usage(const session_backend& b, int own_clients, int timeout_ms = 1500);

enum class close_preference { ask, keep, disconnect };
enum class close_decision { ask, leave_running, end_all };

close_decision decide_on_close(const server_usage& u, close_preference p);

} // namespace opentm::tm_ui
