#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace opentm::tm_ui {

struct target_address {
    QString host;
    quint16 port = 0;   // 0 = none given, use the usual port of the target type
};

// "host", "host:port", "[ipv6]" or "[ipv6]:port"; a bare IPv6 address is a host.
// nullopt if there is no host or the port is not 1..65535
inline std::optional<target_address> parse_target_address(const QString& text) {
    const auto t = text.trimmed();
    target_address out;
    QString port;
    bool has_port = false;

    if (t.startsWith(QLatin1Char('['))) {
        const auto close = t.indexOf(QLatin1Char(']'));
        if (close < 0) return std::nullopt;
        out.host = t.mid(1, close - 1).trimmed();
        const auto rest = t.mid(close + 1);
        if (!rest.isEmpty()) {
            if (!rest.startsWith(QLatin1Char(':'))) return std::nullopt;
            has_port = true;
            port = rest.mid(1);
        }
    } else if (t.count(QLatin1Char(':')) == 1) {
        const auto colon = t.indexOf(QLatin1Char(':'));
        out.host = t.left(colon).trimmed();
        has_port = true;
        port = t.mid(colon + 1);
    } else {
        out.host = t;
    }

    if (out.host.isEmpty()) return std::nullopt;
    if (has_port) {
        bool ok = false;
        out.port = port.trimmed().toUShort(&ok);
        if (!ok || out.port == 0) return std::nullopt;
    }
    return out;
}

inline QString format_target_address(const QString& host, quint16 port) {
    return (host.contains(QLatin1Char(':')) ? QStringLiteral("[%1]:%2") : QStringLiteral("%1:%2")).arg(host).arg(port);
}

} // namespace opentm::tm_ui
