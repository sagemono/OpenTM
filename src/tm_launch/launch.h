#pragma once

#include <QByteArray>
#include <QString>

namespace opentm::tm_launch {

inline constexpr char supervisor_socket[] = "opentm-supervisor";
inline constexpr char gui_socket[]        = "opentm-gui";

QString sibling_executable(const QString& base_name);
bool ensure_supervisor(QString* err, int wait_ms = 6000);
quint16 ensure_server(QString* err);   // returns when the server takes connections
quint16 running_server();   // its port, 0 if the tray has none or does not run; starts nothing
bool wait_until_listening(quint16 port, int wait_ms);

quint16 restart_server(QString* err);

// ends the tray and the server; for the window, which is closing already
bool quit_supervisor();
bool gui_running();   // whether the window of the target manager is open

} // namespace opentm::tm_launch
