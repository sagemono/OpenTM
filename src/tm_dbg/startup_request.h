#pragma once

#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

namespace opentm::tm_ui {

// what the command line wants once the console is ready
struct startup_request {
    struct program {
        QString     path;             // as the console is told: a file here, or a path on the console
        QString     host_file;        // for the symbols, empty if it is on the console
        QString     serve_dir;        // empty = leave as it is
        QStringList arguments;
        bool        reset         = false;
        bool        stop_at_entry = false;
    };
    // a running program: its id, or its file name with or without the extension, or its whole path
    struct process {
        QString                      name;
        std::optional<std::uint32_t> pid;

        bool fits(std::uint32_t its_pid, const QString& its_path) const {
            if (pid) return *pid == its_pid;
            const auto file = its_path.section(QLatin1Char('/'), -1);
            const auto same = [this](const QString& s) { return !s.isEmpty() && s.compare(name, Qt::CaseInsensitive) == 0; };
            return same(its_path) || same(file) || same(file.section(QLatin1Char('.'), 0, 0)) || same(file.section(QLatin1Char('.'), 0, -2));
        }
        QString text() const { return pid ? QStringLiteral("0x%1").arg(*pid, 0, 16) : name; }
    };

    std::optional<program> load;
    std::optional<process> attach_to;

    bool is_empty() const { return !load && !attach_to; }
};

} // namespace opentm::tm_ui
