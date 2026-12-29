#pragma once

#include "startup_request.h"

#include <tm_session/target_record.h>

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

namespace opentm::tm_ui {

struct command_line {
    QString         error;                // for people; nothing else counts then
    bool            help         = false;
    QString         help_text;
    bool            list_targets = false;
    target_record   target;               // no host = none given
    startup_request startup;
    bool            standalone   = false;
    bool            restart_server = false;
    QString         server;               // empty = the usual one
    QString         server_local;
};

// arguments start with the program itself. Looks at files and stored targets only, and starts nothing.
command_line read_command_line(const QStringList& arguments, const QList<target_record>& stored, const std::function<bool(const QString& host)>& known_host);

} // namespace opentm::tm_ui
