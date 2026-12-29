#pragma once

#include "target_record.h"

#include <tm_core/target_type.h>

#include <QList>
#include <QString>

#include <functional>
#include <optional>

namespace opentm::tm_ui {

struct target_query {
    QString text = {};                                     // name of a stored target, or host[:port]
    quint16 port = 0;                                      // 0 = not given
    std::optional<opentm::tm_core::target_type> type = {}; // nullopt = not given
};

struct target_choice {
    std::optional<target_record> target;
    QString                      error;    // for people, if there is no target
    bool                         stored       = false;   // in the target manager
    bool                         port_guessed = false;   // neither the command line nor a stored target says it
    bool                         type_guessed = false;
};

// What a command line means by a target. The name goes first, in any case; then the address, which finds
// a stored target as well. A single word that is neither needs known_host to be taken for an address.
target_choice find_target(const QList<target_record>& stored, const target_query& query, const std::function<bool(const QString& host)>& known_host);

// The connection the session server already has to the console that is wanted, if there is exactly one.
// A guessed port or type does not have to fit.
std::optional<target_record> find_open_target(const QList<target_record>& open, const target_choice& wanted, const std::function<bool(const QString& a, const QString& b)>& same_host);

QString describe_target(const target_record& r);                  // name, address and type
QString describe_targets(const QList<target_record>& targets);    // one line each

} // namespace opentm::tm_ui
