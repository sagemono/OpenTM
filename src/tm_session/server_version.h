#pragma once

#include <QJsonObject>
#include <QString>

namespace opentm::tm_ui {

// Compares a server.version reply with the commit this client was built from.
// Returns what to call the server if it is another build, empty if it is the same
// one or there is no telling (built outside a git checkout).
inline QString other_server_build(const QJsonObject& version, const QString& own_commit) {
    const auto commit = version.value(QStringLiteral("commit")).toString();
    if (commit.isEmpty()) return QStringLiteral("built %1").arg(version.value(QStringLiteral("build")).toString());   // from before it said
    const auto unknown = QLatin1String("unknown");
    if (commit == own_commit || commit.startsWith(unknown) || own_commit.isEmpty() || own_commit.startsWith(unknown)) return {};
    return commit;
}

} // namespace opentm::tm_ui
