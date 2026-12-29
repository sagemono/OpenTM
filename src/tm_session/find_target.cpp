#include "find_target.h"

#include "target_address.h"

#include <QHostAddress>
#include <QObject>
#include <QStringList>

#include <algorithm>

namespace opentm::tm_ui {

using opentm::tm_core::target_type;

QString describe_target(const target_record& r) {
    const auto type = r.type == target_type::cfw_dex ? QStringLiteral("DEX") : QStringLiteral("DECR");
    return QStringLiteral("%1  %2  %3").arg(r.name.isEmpty() ? QStringLiteral("-") : r.name, format_target_address(r.host, r.port), type);
}

QString describe_targets(const QList<target_record>& targets) {
    QStringList lines;
    for (const auto& r : targets) lines << QStringLiteral("  ") + describe_target(r);
    return lines.join(QLatin1Char('\n'));
}

target_choice find_target(const QList<target_record>& stored, const target_query& query, const std::function<bool(const QString& host)>& known_host) {
    const auto text = query.text.trimmed();
    const auto pick = [&stored](const auto& fits) {
        QList<target_record> out;
        std::copy_if(stored.cbegin(), stored.cend(), std::back_inserter(out), fits);
        return out;
    };
    const auto fits_options = [&query](const target_record& r, quint16 port) {
        return (port == 0 || r.port == port) && (!query.type || r.type == *query.type);
    };
    const auto several = [&text](const QList<target_record>& found) {
        return target_choice{std::nullopt, QObject::tr("'%1' fits several targets. Add --port or --type, or use another name:\n%2").arg(text, describe_targets(found))};
    };

    auto named = pick([&](const target_record& r) { return !text.isEmpty() && r.name.compare(text, Qt::CaseInsensitive) == 0; });
    if (!named.isEmpty()) {
        QList<target_record> fitting;
        for (const auto& r : named) if (fits_options(r, query.port)) fitting << r;
        if (fitting.isEmpty()) {
            return {std::nullopt, QObject::tr("the target '%1' has another port or type than the command line:\n%2").arg(text, describe_targets(named))};
        }
        if (fitting.size() == 1) return {fitting.front(), {}, true};
        QList<target_record> exact;
        for (const auto& r : fitting) if (r.name == text) exact << r;
        return exact.size() == 1 ? target_choice{exact.front(), {}, true} : several(fitting);
    }

    const auto unknown = [&] {
        return target_choice{std::nullopt, stored.isEmpty() ? QObject::tr("there is no target '%1', and none is stored in the target manager").arg(text)
                                                            : QObject::tr("there is no target '%1'. Stored in the target manager:\n%2").arg(text, describe_targets(stored))};
    };
    const auto address = parse_target_address(text);
    if (!address || address->host.contains(QLatin1Char(' '))) return unknown();

    const quint16 port = query.port != 0 ? query.port : address->port;
    const auto at = pick([&](const target_record& r) { return r.host.compare(address->host, Qt::CaseInsensitive) == 0 && fits_options(r, port); });
    if (!at.isEmpty()) {
        // the same console stored twice is not a choice to make
        const bool same = std::all_of(at.cbegin(), at.cend(), [&](const target_record& r) { return r.port == at.front().port && r.type == at.front().type; });
        return same ? target_choice{at.front(), {}, true} : several(at);
    }

    const bool only_a_word = port == 0 && !query.type && !address->host.contains(QLatin1Char('.')) && QHostAddress(address->host).isNull();
    if (only_a_word && !known_host(address->host)) return unknown();

    target_record r;
    r.host = address->host;
    const auto by_port = opentm::tm_core::target_type_for_port(port);
    if (query.type) r.type = *query.type;
    else if (by_port != target_type::unknown) r.type = by_port;
    r.port = port != 0 ? port : opentm::tm_core::default_deci3_port(r.type);
    r.name = format_target_address(r.host, r.port);
    r.id   = r.name;
    return {r, {}, false, port == 0, !query.type};
}

std::optional<target_record> find_open_target(const QList<target_record>& open, const target_choice& wanted, const std::function<bool(const QString& a, const QString& b)>& same_host) {
    if (!wanted.target) return std::nullopt;
    std::optional<target_record> found;
    for (const auto& r : open) {
        if (!wanted.port_guessed && r.port != wanted.target->port) continue;
        if (!wanted.type_guessed && r.type != wanted.target->type) continue;
        if (r.host.compare(wanted.target->host, Qt::CaseInsensitive) != 0 && !same_host(r.host, wanted.target->host)) continue;
        if (found) return std::nullopt;
        found = r;
    }
    return found;
}

} // namespace opentm::tm_ui
