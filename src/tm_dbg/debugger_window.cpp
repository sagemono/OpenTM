#include "debugger_window.h"

#include "debugger_panel.h"

#include <tm_session/target_address.h>

#include <tm_core/target_type.h>

#include <QApplication>
#include <QCloseEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QComboBox>
#include <QVariantMap>
#include <QJsonArray>
#include <QLineEdit>
#include <tm_session/rpc_client.h>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStringList>
#include <QStatusBar>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWidget>

namespace opentm::tm_ui {

debugger_window::debugger_window(const session_backend& backend, const target_record& target, QWidget* parent) : QMainWindow(parent), backend_(backend), target_(target)
{
    build_ui();
    if (backend_.k == session_backend::kind::in_process) {
        if (!target_.host.isEmpty()) attach();
    } else {
        discover_targets();
    }
}

debugger_window::~debugger_window() = default;

void debugger_window::build_ui() {
    setWindowTitle(tr("OpenTM Debugger"));
    resize(1100, 720);

    auto* bar = addToolBar(tr("Target"));
    bar->setMovable(false);
    bar->addWidget(new QLabel(tr("Target  "), this));

    target_box_ = new QComboBox(this);
    target_box_->setEditable(true);
    target_box_->setMinimumWidth(280);
    target_box_->lineEdit()->setPlaceholderText(tr("10.0.0.231 or 10.0.0.231:1000"));
    if (!target_.host.isEmpty()) target_box_->setEditText(format_target_address(target_.host, target_.port));
    bar->addWidget(target_box_);

    type_box_ = new QComboBox(this);
    type_box_->addItem(tr("DECR devkit"), static_cast<int>(opentm::tm_core::target_type::decr_tcp));
    type_box_->addItem(tr("DEX console"), static_cast<int>(opentm::tm_core::target_type::cfw_dex));
    type_box_->setToolTip(tr("DECR devkits listen on port 8530, debug stations and consoles on DEX firmware on port 1000"));
    select_type(target_.type);
    bar->addWidget(type_box_);

    attach_btn_ = new QPushButton(tr("Attach"), this);
    bar->addWidget(attach_btn_);

    auto* symbols_btn = new QPushButton(tr("Symbols..."), this);
    symbols_btn->setToolTip(tr("Load function names from the .elf or the .self it was built into"));
    bar->addWidget(symbols_btn);
    connect(symbols_btn, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(
            this, tr("Load symbols"), target_.file_server_dir,
            tr("Executables (*.elf *.self *.prx *.sprx);;All files (*)"));
        if (!path.isEmpty()) panel_->load_symbols(path);
    });
    connect(attach_btn_, &QPushButton::clicked, this, &debugger_window::attach);
    connect(target_box_->lineEdit(), &QLineEdit::returnPressed, this, &debugger_window::attach);
    connect(target_box_, &QComboBox::currentIndexChanged, this, &debugger_window::follow_target_choice);
    connect(target_box_->lineEdit(), &QLineEdit::textEdited, this, [this](const QString& text) {
        if (const auto address = parse_target_address(text)) select_type(opentm::tm_core::target_type_for_port(address->port));
    });

    panel_ = new debugger_panel(this);
    build_panes();
    auto* view_menu = menuBar()->addMenu(tr("&View"));
    connect(view_menu, &QMenu::aboutToShow, this, [this, view_menu] {
        view_menu->clear();
        for (const auto& id : pane_order()) {
            if (auto* dock = docks_.value(id)) view_menu->addAction(dock->toggleViewAction());
        }
        view_menu->addSeparator();
        view_menu->addAction(tr("Reset Layout"), this, [this] { reset_layout(); });
    });

    // apart from the state, which changes all the time and would hide it
    server_warning_ = new QLabel(this);
    server_warning_->setStyleSheet(QStringLiteral("color: #b45309; font-weight: bold;"));
    server_warning_->hide();
    statusBar()->addWidget(server_warning_);

    state_ = new QLabel(tr("not attached"), this);
    statusBar()->addPermanentWidget(state_);

    connect(panel_, &debugger_panel::log_message, this, &debugger_window::append_log);
}

void debugger_window::closeEvent(QCloseEvent* e) {
    save_layout();
    if (session_ && panel_) {
        panel_->release_process();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 250);
    }
    QMainWindow::closeEvent(e);
}

void debugger_window::try_symbols_for(const QString& kit_path) {
    if (!panel_ || panel_->has_symbols() || kit_path.isEmpty()) return;

    QStringList dirs;
    if (!target_.file_server_dir.isEmpty()) dirs << target_.file_server_dir;
    const auto local = qEnvironmentVariable("LOCALAPPDATA");
    if (!local.isEmpty() && !target_.name.isEmpty()) {
        dirs << QDir(local).absoluteFilePath(QStringLiteral("OpenTM/app_home/") + target_.name);
    }
    if (dirs.isEmpty()) {
        append_log(tr("-- nowhere to look for symbols; use Symbols... to pick the .elf or .self"));
        return;
    }

    const auto base = QFileInfo(kit_path).completeBaseName();
    for (const auto& dir : dirs) {
        for (const auto& suffix : {QStringLiteral(".elf"), QStringLiteral(".self")}) {
            const QFileInfo candidate(QDir(dir), base + suffix);
            if (!candidate.isFile()) continue;
            if (panel_->load_symbols(candidate.absoluteFilePath())) return;
        }
    }
    append_log(tr("-- no symbols for '%1' in %2. Use Symbols... to point at the .elf or the .self it was built into.").arg(base, dirs.join(QStringLiteral(", "))));
}

void debugger_window::build_panes() {
    setDockNestingEnabled(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::GroupedDragging);

    addToolBarBreak();
    addToolBar(panel_->run_toolbar());
    auto* code = panel_->code_widget();
    code->setMinimumSize(420, 260);
    setCentralWidget(code);

    for (const auto& pane : panel_->panes()) {
        auto* dock = new QDockWidget(pane.title, this);
        dock->setObjectName(pane.id);
        dock->setWidget(pane.body);
        dock->setAllowedAreas(Qt::AllDockWidgetAreas);
        addDockWidget(pane.area, dock);
        docks_.insert(pane.id, dock);
    }
    reset_layout();
    restore_layout();
}

QStringList debugger_window::pane_order() {
    return {QStringLiteral("pane_registers"), QStringLiteral("pane_memory"),
            QStringLiteral("pane_callstack"), QStringLiteral("pane_threads"),
            QStringLiteral("pane_modules"),   QStringLiteral("pane_process"),
            QStringLiteral("pane_breakpoints"), QStringLiteral("pane_log")};
}

void debugger_window::reset_layout() {
    auto at = [this](const QString& id) { return docks_.value(id); };
    for (const auto& id : {QStringLiteral("pane_registers"), QStringLiteral("pane_memory")}) {
        if (auto* d = at(id)) { d->setFloating(false); d->show(); addDockWidget(Qt::RightDockWidgetArea, d); }
    }
    const QStringList bottom{QStringLiteral("pane_callstack"), QStringLiteral("pane_threads"), QStringLiteral("pane_modules"), QStringLiteral("pane_process"), QStringLiteral("pane_log")};
    QDockWidget* previous = nullptr;
    for (const auto& id : bottom) {
        auto* d = at(id);
        if (!d) continue;
        d->setFloating(false);
        d->show();
        addDockWidget(Qt::BottomDockWidgetArea, d);
        if (previous) tabifyDockWidget(previous, d);
        previous = d;
    }
    if (auto* first = at(QStringLiteral("pane_callstack"))) first->raise();
}

void debugger_window::save_layout() {
    QSettings s;
    s.setValue(QStringLiteral("debugger/panes"), saveState(3));
}

void debugger_window::restore_layout() {
    QSettings s;
    const auto state = s.value(QStringLiteral("debugger/panes")).toByteArray();
    if (!state.isEmpty()) restoreState(state, 3);
}

void debugger_window::append_log(const QString& line) {
    if (panel_) panel_->append_log_line(line);
}

void debugger_window::set_state(const QString& text) {
    if (state_) state_->setText(text);
}

void debugger_window::select_type(opentm::tm_core::target_type type) {
    const int row = type_box_->findData(static_cast<int>(type));
    if (row >= 0) type_box_->setCurrentIndex(row);
}

void debugger_window::follow_target_choice(int row) {
    const auto data = target_box_->itemData(row).toMap();
    if (const auto t = opentm::tm_core::target_type_from_string(data.value(QStringLiteral("type")).toString().toStdString())) {
        select_type(*t);
    }
}

std::optional<target_record> debugger_window::selected_target() const {
    const auto type = static_cast<opentm::tm_core::target_type>(type_box_->currentData().toInt());
    const auto text = target_box_->currentText().trimmed();

    target_record r = target_;
    r.type = type;

    const int row = target_box_->findText(text, Qt::MatchFixedString);
    const auto data = row >= 0 ? target_box_->itemData(row).toMap() : QVariantMap{};
    if (!data.isEmpty()) {
        r.host = data.value(QStringLiteral("host")).toString();
        r.port = static_cast<quint16>(data.value(QStringLiteral("port")).toInt());
        if (data.value(QStringLiteral("type")).toString().toStdString() == opentm::tm_core::target_type_string(type)) {
            r.id   = data.value(QStringLiteral("handle")).toString();
            r.name = data.value(QStringLiteral("name")).toString();
            return r;
        }
        // open on the server as the other type: that session can never work, so ask for a new one
        r.port = opentm::tm_core::default_deci3_port(type);
    } else {
        const auto address = parse_target_address(text);
        if (!address) return std::nullopt;
        r.host = address->host;
        r.port = address->port != 0 ? address->port : opentm::tm_core::default_deci3_port(type);
    }
    // with the port in it, so it cannot collide with a session for the same console on another port
    r.name = format_target_address(r.host, r.port);
    r.id   = r.name;
    return r;
}

void debugger_window::discover_targets() {
    if (backend_.k == session_backend::kind::in_process) return;

    auto* probe = new rpc_client(this);
    const bool ok = (backend_.k == session_backend::kind::remote_local) ? probe->connect_local(backend_.local_name) : probe->connect_tcp(backend_.host, backend_.port);
    if (!ok) {
        append_log(tr("-- could not ask the session server what it has open"));
        probe->deleteLater();
        return;
    }

    probe->call(QStringLiteral("target.list"), {}, [this, probe](bool called, const QJsonObject& reply, const QString& err) {
        probe->deleteLater();
        if (!called) {
            append_log(tr("-- target.list failed: %1").arg(err));
            return;
        }
        const auto targets = reply.value(QStringLiteral("targets")).toArray();
        const bool wanted  = !target_.host.isEmpty();   // named on the command line

        target_box_->clear();
        int preferred = -1;
        for (const auto& v : targets) {
            const auto o = v.toObject();
            const auto host = o.value(QStringLiteral("host")).toString();
            const auto name = o.value(QStringLiteral("name")).toString();
            const auto port = static_cast<quint16>(o.value(QStringLiteral("port")).toInt());
            const auto address = format_target_address(host, port);
            const auto label = (name.isEmpty() || name == host || name == address) ? address : QStringLiteral("%1  (%2)").arg(name, address);
            QVariantMap data{
                {QStringLiteral("handle"), o.value(QStringLiteral("target")).toString()},
                {QStringLiteral("name"),   name},
                {QStringLiteral("host"),   host},
                {QStringLiteral("port"),   port},
                {QStringLiteral("type"),   o.value(QStringLiteral("type")).toString()},
                {QStringLiteral("text"),   label},
            };
            target_box_->addItem(label, data);
            if (wanted && host == target_.host && port == target_.port) preferred = target_box_->count() - 1;
        }

        if (target_box_->count() == 0) {
            append_log(wanted ? tr("-- the session server has no console open yet")
                              : tr("-- the session server has no console open. Connect one in the target manager, or type a host here."));
        } else {
            append_log(tr("-- %1 console(s) open on the server").arg(target_box_->count()));
        }

        if (preferred >= 0) {
            target_box_->setCurrentIndex(preferred);
        } else if (wanted) {
            target_box_->setCurrentIndex(-1);
            target_box_->setEditText(format_target_address(target_.host, target_.port));
        } else if (target_box_->count() > 0) {
            target_box_->setCurrentIndex(0);
        }
        if (wanted) select_type(target_.type);

        if (wanted || target_box_->count() == 1) attach();   // named, or one console and nothing to choose
    });
}

void debugger_window::attach() {
    const auto chosen = selected_target();
    if (!chosen) {
        append_log(target_box_->currentText().trimmed().isEmpty()
                       ? tr("!! no target given")
                       : tr("!! '%1' is not a host or host:port").arg(target_box_->currentText()));
        return;
    }
    target_ = *chosen;
    const auto host = format_target_address(target_.host, target_.port);

    if (session_) {
        session_->disconnect(this);
        session_->disconnect(panel_);
        panel_->disconnect(session_);
        session_->deleteLater();
        session_ = nullptr;
    }
    ready_ = false;
    asked_for_processes_ = false;
    pid_ = 0;
    panel_->on_session_invalidated();

    QString err;
    session_ = make_session(backend_, this, &err);
    if (!session_) {
        append_log(tr("!! %1").arg(err));
        set_state(tr("no session"));
        return;
    }
    if (!backend_.fallback_reason.isEmpty()) {
        append_log(tr("** %1").arg(backend_.fallback_reason));
    }

    switch (backend_.k) {
    case session_backend::kind::in_process:
        append_log(tr("-- this process owns the console session. The target manager cannot hold it at the same time."));
        break;
    case session_backend::kind::remote_tcp:
        append_log(tr("-- attaching through the session server at %1:%2").arg(backend_.host).arg(backend_.port));
        break;
    case session_backend::kind::remote_local:
        append_log(tr("-- attaching through the session server '%1'").arg(backend_.local_name));
        break;
    }

    wire_session();
    session_->set_target(target_);
    session_->connect_to_target();
    set_state(tr("attaching to %1...").arg(host));

    if (session_->is_session_ready()) {
        ready_ = true;
        ask_for_process_list();
    }
}

void debugger_window::ask_for_process_list() {
    if (!session_ || !ready_ || asked_for_processes_) return;
    asked_for_processes_ = true;
    session_->refresh_process_list();
}

void debugger_window::wire_session() {
    auto* s = session_;
    auto* d = panel_;

    d->set_supported(s->supports_debugger(), tr("this session cannot reach a debug agent"));

    connect(s, &session_api::log_message, this, &debugger_window::append_log);
    server_warning_->hide();
    connect(s, &session_api::server_build_differs, this, [this](const QString& server, const QString& own) {
        server_warning_->setText(tr("Session server is another build - quit the OpenTM tray and start again"));
        server_warning_->setToolTip(tr("Server: %1\nThis debugger: %2").arg(server, own));
        server_warning_->show();
    });
    connect(s, &session_api::error, this, [this](const QString& m) {
        if (m.contains(QLatin1String("unknown method 'debug."))) {
            if (!warned_stale_) {
                warned_stale_ = true;
                append_log(tr("!! the session server does not know the debugger verbs, so it is older than this build. Restart it with 'opentm_dbg --restart-server' (this drops the sessions it is holding), or quit the OpenTM tray and start again."));
                set_state(tr("session server is out of date"));
            }
            return;
        }
        append_log(QStringLiteral("!! ") + m);
        if (m.startsWith(QLatin1String("target.open:"))) set_state(tr("could not open the target: %1").arg(m.section(QLatin1Char(':'), 1).trimmed()));
    });

    connect(d, &debugger_panel::memory_requested,           s, &session_api::debug_read_memory);
    connect(d, &debugger_panel::memory_write_requested,     s, &session_api::debug_write_memory);
    connect(d, &debugger_panel::registers_requested,        s, &session_api::debug_read_registers);
    connect(d, &debugger_panel::gpr_write_requested,        s, &session_api::debug_write_gpr);
    connect(d, &debugger_panel::breakpoint_add_requested,   s, &session_api::debug_set_breakpoint);
    connect(d, &debugger_panel::breakpoint_clear_requested, s, &session_api::debug_clear_breakpoint);
    connect(d, &debugger_panel::watchpoint_set_requested,   s, &session_api::debug_set_watchpoint);
    connect(d, &debugger_panel::watchpoint_clear_requested, s, &session_api::debug_clear_watchpoint);
    connect(d, &debugger_panel::resume_requested,           s, &session_api::debug_resume);
    connect(d, &debugger_panel::halt_requested,             s, &session_api::debug_halt);
    connect(d, &debugger_panel::step_requested,             s, &session_api::debug_step_to);
    connect(d, &debugger_panel::threads_requested,          s, &session_api::refresh_threads);
    connect(d, &debugger_panel::modules_requested,          s, &session_api::refresh_modules);
    connect(s, &session_api::modules_ready,                 d, &debugger_panel::on_modules_ready);

    connect(s, &session_api::debug_memory_ready,       d, &debugger_panel::on_memory_ready);
    connect(s, &session_api::debug_memory_read_failed, d, &debugger_panel::on_memory_read_failed);
    connect(s, &session_api::debug_registers_ready,    d, &debugger_panel::on_registers_ready);
    connect(s, &session_api::debug_breakpoint_added,   d, &debugger_panel::on_breakpoint_added);
    connect(s, &session_api::debug_breakpoint_removed, d, &debugger_panel::on_breakpoint_removed);
    connect(s, &session_api::debug_watchpoint_changed, d, &debugger_panel::on_watchpoint_changed);
    connect(s, &session_api::debug_thread_stopped,     d, &debugger_panel::on_thread_stopped);
    connect(s, &session_api::debug_running_changed,    d, &debugger_panel::on_running_changed);
    connect(s, &session_api::debug_halt_finished,      d, &debugger_panel::on_halt_finished);
    connect(s, &session_api::debug_process_changed,    d, &debugger_panel::on_process_changed);
    connect(d, &debugger_panel::thread_list_refresh_requested, this, [this] {
        if (session_ && pid_ != 0) session_->refresh_threads(pid_);
    });
    connect(s, &session_api::session_invalidated,      d, &debugger_panel::on_session_invalidated);
    connect(s, &session_api::threads_ready,            d, &debugger_panel::on_threads_ready);
    connect(s, &session_api::process_list_ready, d,
            [this, s, d](QList<session_api::process_summary> processes) {
                if (processes.isEmpty()) {
                    if (pid_ != 0) {
                        append_log(tr("-- process 0x%1 has ended").arg(pid_, 0, 16));
                        pid_ = 0;
                        d->on_session_invalidated();
                    }
                    set_state(tr("attached, no process running"));
                    return;
                }
                // the list comes again whenever a process starts or ends, or another client asks
                for (const auto& p : processes) {
                    if (p.pid == pid_) return;
                }
                const auto pid = processes.front().pid;
                pid_ = pid;
                s->debug_set_process(pid);
                s->refresh_threads(pid);
                d->on_process_ready(pid, processes.front().info);
                self_path_ = QString::fromStdString(processes.front().info.self_path);
                try_symbols_for(self_path_);
                d->setEnabled(true);
                set_state(tr("attached to pid 0x%1").arg(pid, 0, 16));
            });

    connect(s, &session_api::session_ready, this, [this](std::uint16_t, std::uint16_t) {
        ready_ = true;
        set_state(tr("session ready, looking for a process"));
        ask_for_process_list();
    });
    connect(s, &session_api::debug_agent_ready, this, [this] { ask_for_process_list(); });
    connect(s, &session_api::session_invalidated, this, [this] {
        ready_ = false;
        asked_for_processes_ = false;
        pid_ = 0;
    });
    connect(s, &session_api::connection_state_changed, this, [this](opentm::tm_core::tcp_connection::state st) {
        using state = opentm::tm_core::tcp_connection::state;
        if (st != state::disconnected && st != state::error_state) return;
        set_state(tr("not connected to %1").arg(format_target_address(target_.host, target_.port)));
    });
    connect(s, &session_api::protocol_rejected, this,
            [this](quint32, const QString& name, quint8 status) {
        if (status != 0x02) return;
        append_log(tr("!! %1 is owned by another connection. Both apps have to go through the same session server: start the target manager without --standalone, and leave background sessions on in its Preferences.").arg(name));
        set_state(tr("%1 owned by another connection").arg(name));
    });
    connect(s, &session_api::target_went_down, this, [this](const QString& why) {
        set_state(tr("target down: %1").arg(why));
    });
}

} // namespace opentm::tm_ui
