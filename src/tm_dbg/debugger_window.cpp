#include "debugger_window.h"

#include "debugger_panel.h"

#include <tm_session/load_reply.h>
#include <tm_session/symbol_files.h>
#include <tm_session/target_address.h>
#include <tm_ui/load_executable_dialog.h>
#include <tm_ui/icons.h>
#include <tm_ui/panels/console_panel.h>
#include <tm_ui/save_text.h>

#include <tm_core/target_type.h>

#include <QApplication>
#include <QCloseEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QAction>
#include <QActionGroup>
#include <QComboBox>
#include <QVariantMap>
#include <QJsonArray>
#include <QLineEdit>
#include <tm_session/remote_session.h>
#include <tm_session/reset_choice.h>
#include <tm_session/rpc_client.h>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QTimer>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStringList>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <utility>

namespace opentm::tm_ui {

static constexpr int restart_limit_ms = 125000;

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
    resize(1200, 900);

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

    // the text is not shown, but screen readers use it
    const auto button = [this, bar](const QString& icon, const QString& name, const QString& what) {
        auto* b = new QToolButton(this);
        b->setText(name);
        b->setIcon(app_icon(icon));
        b->setIconSize(QSize(20, 20));
        b->setToolButtonStyle(Qt::ToolButtonIconOnly);
        b->setAutoRaise(true);
        b->setToolTip(QStringLiteral("<b>%1</b><br>%2").arg(name, what));
        bar->addWidget(b);
        return b;
    };
    attach_btn_ = button(QStringLiteral("connect"), tr("Attach"), tr("Connect to the console and debug the program that runs there"));
    detach_btn_ = button(QStringLiteral("disconnect"), tr("Detach"), tr("Remove the breakpoints, let the program run on and disconnect from the console, so another tool can use it"));
    load_btn_   = button(QStringLiteral("load"), tr("Load..."), tr("Start a program for debugging. It stops at main() or before its first instruction."));
    connect(detach_btn_, &QToolButton::clicked, this, &debugger_window::detach);
    connect(load_btn_, &QToolButton::clicked, this, &debugger_window::load_program);

    build_reset_button(bar);
    auto* symbols_btn = button(QStringLiteral("symbols"), tr("Symbols..."), tr("Load function names from the .elf or the .self it was built into"));
    connect(symbols_btn, &QToolButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(
            this, tr("Load symbols"), target_.file_server_dir,
            tr("Executables (*.elf *.self *.prx *.sprx);;All files (*)"));
        if (!path.isEmpty()) panel_->load_symbols(path);
    });
    connect(attach_btn_, &QToolButton::clicked, this, &debugger_window::attach);
    connect(target_box_->lineEdit(), &QLineEdit::returnPressed, this, &debugger_window::attach);
    connect(target_box_, &QComboBox::currentIndexChanged, this, &debugger_window::follow_target_choice);
    connect(target_box_->lineEdit(), &QLineEdit::textEdited, this, [this](const QString& text) {
        if (const auto address = parse_target_address(text)) select_type(opentm::tm_core::target_type_for_port(address->port));
    });

    panel_ = new debugger_panel(this);
    connect(panel_->tty(), &console_panel::save_requested, this, [this] {
        const auto result = save_text_as(this, panel_->tty()->current_text(), panel_->tty()->current_channel_name());
        if (!result.isEmpty()) append_log(tr("-- %1").arg(result));
    });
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
    refresh_buttons();
}

void debugger_window::refresh_buttons() {
    const bool idle = detach_ == detach_step::none;
    attach_btn_->setEnabled(idle);
    detach_btn_->setEnabled(idle && session_);
    load_btn_->setEnabled(idle && session_ && ready_ && !pending_load_);
    reset_btn_->setEnabled(idle && session_ && ready_ && !pending_load_);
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
    const auto names = elf_names_for(kit_path) << base + QStringLiteral(".self");
    for (const auto& dir : dirs) {
        for (const auto& name : names) {
            const QFileInfo candidate(QDir(dir), name);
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
    code->setMinimumSize(420, 120);
    // the panes at the right keep the full height
    setCorner(Qt::TopRightCorner, Qt::RightDockWidgetArea);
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
    return {QStringLiteral("pane_source"),    QStringLiteral("pane_registers"), QStringLiteral("pane_memory"),
            QStringLiteral("pane_callstack"), QStringLiteral("pane_tty"), QStringLiteral("pane_threads"),
            QStringLiteral("pane_modules"),   QStringLiteral("pane_process"),
            QStringLiteral("pane_breakpoints"), QStringLiteral("pane_log")};
}

void debugger_window::reset_layout() {
    auto at = [this](const QString& id) { return docks_.value(id); };
    if (auto* d = at(QStringLiteral("pane_source"))) {
        d->setFloating(false);
        d->show();
        addDockWidget(Qt::TopDockWidgetArea, d);
        resizeDocks({d}, {360}, Qt::Vertical);
    }
    for (const auto& id : {QStringLiteral("pane_registers"), QStringLiteral("pane_memory")}) {
        if (auto* d = at(id)) { d->setFloating(false); d->show(); addDockWidget(Qt::RightDockWidgetArea, d); }
    }
    const QStringList bottom{QStringLiteral("pane_callstack"), QStringLiteral("pane_tty"), QStringLiteral("pane_threads"), QStringLiteral("pane_modules"), QStringLiteral("pane_process"), QStringLiteral("pane_log")};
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
    s.setValue(QStringLiteral("debugger/panes"), saveState(5));
}

void debugger_window::restore_layout() {
    QSettings s;
    const auto state = s.value(QStringLiteral("debugger/panes")).toByteArray();
    if (state.isEmpty() || restoreState(state, 5)) return;
    // from before the TTY pane: keep that layout and put the pane beside the call stack
    if (!restoreState(state, 4)) return;
    auto* tty   = docks_.value(QStringLiteral("pane_tty"));
    auto* stack = docks_.value(QStringLiteral("pane_callstack"));
    if (!tty || !stack) return;
    tty->setFloating(false);
    tabifyDockWidget(stack, tty);
    tty->show();
    stack->raise();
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
            // attaching sends the whole record, which would reset the directory another program chose
            if (r.id != target_.id || r.file_server_dir.isEmpty()) r.file_server_dir = data.value(QStringLiteral("serve_dir")).toString();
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
    if (r.host != target_.host) r.file_server_dir.clear();   // chosen for another console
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
                {QStringLiteral("serve_dir"), o.value(QStringLiteral("serve_dir")).toString()},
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

void debugger_window::drop_session() {
    if (session_) {
        session_->disconnect(this);
        session_->disconnect(panel_);
        session_->disconnect(panel_->tty());
        panel_->disconnect(session_);
        session_->deleteLater();
        session_ = nullptr;
    }
    ready_ = false;
    asked_for_processes_ = false;
    pid_ = 0;
    detach_ = detach_step::none;
    pending_load_.reset();
    restarting_ = false;
    restarting_for_.clear();
    panel_->set_run_to_main(false);
    panel_->on_session_invalidated();
    refresh_buttons();
}

void debugger_window::attach() {
    if (detach_ != detach_step::none) return;
    const auto chosen = selected_target();
    if (!chosen) {
        append_log(target_box_->currentText().trimmed().isEmpty()
                       ? tr("!! no target given")
                       : tr("!! '%1' is not a host or host:port").arg(target_box_->currentText()));
        return;
    }
    target_ = *chosen;
    const auto host = format_target_address(target_.host, target_.port);

    drop_session();

    QString err;
    session_ = make_session(backend_, this, &err);
    if (!session_ && backend_.start_server) {
        // the target manager ended it while nothing was attached
        append_log(tr("-- starting the session server again"));
        if (const auto port = backend_.start_server(&err)) {
            backend_.port = port;
            session_ = make_session(backend_, this, &err);
        }
    }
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

    if (auto* remote = qobject_cast<remote_session*>(session_)) remote->keep_server_settings(true);
    wire_session();
    session_->set_target(target_);
    session_->connect_to_target();
    set_state(tr("attaching to %1...").arg(host));

    if (session_->is_session_ready()) {
        ready_ = true;
        ask_for_process_list();
    }
    refresh_buttons();
}

void debugger_window::detach() {
    if (!session_ || detach_ != detach_step::none) return;
    if (backend_.k == session_backend::kind::in_process) {
        begin_detach(true);
        return;
    }

    // the console connection belongs to the session server, and others may be using it as well
    detach_ = detach_step::asking;
    refresh_buttons();
    auto* probe = new rpc_client(session_);
    const auto decide = [this, probe](int others) {
        probe->deleteLater();
        if (others == 0) {
            begin_detach(true);
            return;
        }
        QMessageBox box(QMessageBox::Question, tr("Detach"),
                        others > 0 ? tr("%n other program(s) are using the session server and may need this console connection.", nullptr, others)
                                   : tr("Could not find out whether other programs use this console connection."),
                        QMessageBox::Cancel, this);
        box.setInformativeText(tr("Disconnecting frees the console for tools like Target Manager, but cuts off everything that goes through the session server."));
        auto* drop = box.addButton(tr("Disconnect Console"), QMessageBox::DestructiveRole);
        auto* keep = box.addButton(tr("Keep Connection"), QMessageBox::AcceptRole);
        box.setDefaultButton(keep);
        const QPointer<session_api> before = session_;
        box.exec();
        if (!before || before != session_ || detach_ != detach_step::asking) return;   // went away while asking
        if (box.clickedButton() == drop || box.clickedButton() == keep) {
            begin_detach(box.clickedButton() == drop);
        } else {
            detach_ = detach_step::none;
            refresh_buttons();
        }
    };
    const bool ok = (backend_.k == session_backend::kind::remote_local) ? probe->connect_local(backend_.local_name) : probe->connect_tcp(backend_.host, backend_.port);
    if (!ok) {
        decide(-1);
        return;
    }
    probe->call(QStringLiteral("server.status"), {}, [decide](bool called, const QJsonObject& r, const QString&) {
        // not counting this question, the debugger itself and the tray that owns the server
        const int others = r.value(QStringLiteral("clients")).toInt() - 2 - (r.value(QStringLiteral("has_owner")).toBool() ? 1 : 0);
        // the box runs an event loop, which must not happen inside the reply handler
        QTimer::singleShot(0, qApp, [decide, n = called ? std::max(others, 0) : -1] { decide(n); });
    });
}

void debugger_window::begin_detach(bool disconnect_console) {
    detach_ = detach_step::releasing;
    detach_disconnects_ = disconnect_console;
    pending_load_.reset();
    refresh_buttons();
    set_state(tr("detaching..."));
    if (!ready_ || pid_ == 0) {   // nothing to let go of
        finish_release();
        return;
    }
    // requests are answered in order: once this one is, the breakpoints are gone and the threads run
    panel_->release_process();
    session_->refresh_process_list();
    QTimer::singleShot(3000, session_, [this] {
        if (detach_ == detach_step::releasing) finish_release();
    });
}

void debugger_window::finish_release() {
    if (!detach_disconnects_) {
        finish_detach();
        return;
    }
    detach_ = detach_step::disconnecting;
    QTimer::singleShot(4000, session_, [this] {
        if (detach_ != detach_step::disconnecting) return;
        append_log(tr("!! the session server did not confirm the disconnect"));
        finish_detach();
    });
    session_->disconnect_from_target();   // connection_state_changed tells when it is done
}

void debugger_window::finish_detach() {
    const auto host = format_target_address(target_.host, target_.port);
    const bool kept = !detach_disconnects_;
    drop_session();
    append_log(kept ? tr("-- detached, the session server keeps its connection to %1").arg(host) : tr("-- detached, %1 is free for other tools").arg(host));
    set_state(kept ? tr("detached, connection kept") : tr("detached from %1").arg(host));
}

void debugger_window::load_program() {
    if (!session_ || !ready_ || detach_ != detach_step::none || pending_load_) return;
    const QPointer<session_api> before = session_;
    const auto still_there = [&] { return before && before == session_ && ready_ && detach_ == detach_step::none; };

    load_executable_dialog dlg(target_.file_server_dir, target_.home_dir, this);
    dlg.force_debugging();
    dlg.describe_reset(reset_choice_text());
    if (dlg.exec() != QDialog::Accepted) return;
    const auto r = dlg.selection();
    if (!still_there()) {
        append_log(tr("!! not loaded, the session is gone"));
        return;
    }
    if (r.path.isEmpty()) return;
    if (r.reset_target && reset_mode_ == target_record::reset_release_mode) {
        append_log(tr("!! not loaded: the console has no debug agent in Release Mode. Choose another mode at the reset button."));
        set_state(tr("not loaded, Release Mode cannot debug"));
        return;
    }
    if (!r.is_device_path && !QFileInfo(r.path).isFile()) {
        append_log(tr("!! there is no file '%1'").arg(r.path));
        set_state(tr("not loaded, no such file"));
        return;
    }

    program_to_load p;
    p.path       = r.path;
    p.on_console = r.is_device_path;
    p.serve_dir  = !r.file_serving_dir.isEmpty() ? r.file_serving_dir : r.is_device_path ? QString() : QFileInfo(r.path).absolutePath();
    p.run_to_main = r.run_to_main;
    p.options    = target_.load;
    p.options.cmdline             = r.cmdline;
    p.options.home_dir            = r.home_dir;
    p.options.reset_target        = r.reset_target;
    p.options.reset_kind          = reset_kind_;
    p.options.reset_mode          = reset_mode_;
    p.options.clear_streams       = r.clear_streams;
    p.options.enable_debug_module = true;
    p.options.disable_ppu_debug   = false;
    p.options.disable_spu_debug   = r.disable_spu_debug;

    if (pid_ == 0) {
        start_load(p);
        return;
    }

    const auto running = self_path_.isEmpty() ? tr("process 0x%1").arg(pid_, 0, 16) : self_path_;
    const auto answer = QMessageBox::question(this, tr("Load"), tr("%1 is still running. The console runs one program at a time.\n\nEnd it and load the new one?").arg(running),
                                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
    if (answer != QMessageBox::Yes || !still_there()) return;
    if (pid_ == 0) {   // ended by itself meanwhile
        start_load(p);
        return;
    }
    const auto pid = pid_;
    pending_load_ = p;
    refresh_buttons();
    set_state(tr("ending process 0x%1...").arg(pid, 0, 16));
    session_->terminate_process(pid);
    QTimer::singleShot(10000, session_, [this, pid] {
        if (!pending_load_ || pid_ != pid) return;
        pending_load_.reset();
        refresh_buttons();
        append_log(tr("!! process 0x%1 did not end, nothing loaded").arg(pid, 0, 16));
        set_state(tr("attached to pid 0x%1").arg(pid, 0, 16));
    });
}

void debugger_window::start_load(const program_to_load& p) {
    if (!p.serve_dir.isEmpty()) {
        target_.file_server_dir = p.serve_dir;
        session_->set_file_serving_dir(p.serve_dir);
    }
    panel_->clear_symbols();   // those of the last program would name the wrong things
    if (!p.on_console) load_symbols_beside(p.path);
    panel_->set_run_to_main(p.run_to_main);
    const auto name = QFileInfo(p.path).fileName();
    set_state(p.options.reset_target ? tr("restarting the console, then loading %1...").arg(name) : tr("loading %1...").arg(name));
    session_->load_executable(p.path, p.options);

    if (p.options.reset_target) expect_restart(name);
}

void debugger_window::expect_restart(const QString& program) {
    restarting_     = true;
    restarting_for_ = program;
    // the session gives a load up after 120 s
    QTimer::singleShot(restart_limit_ms, session_, [this, restart = ++restarts_] {
        if (restart != restarts_ || !restarting_) return;
        restarting_ = false;
        append_log(restarting_for_.isEmpty() ? tr("!! the console did not come back in time") : tr("!! the console did not come back in time, %1 is not loaded").arg(restarting_for_));
        restarting_for_.clear();
        panel_->set_run_to_main(false);
        set_state(ready_ ? tr("not loaded") : tr("not connected to %1").arg(format_target_address(target_.host, target_.port)));
    });
}

void debugger_window::build_reset_button(QToolBar* bar) {
    QSettings settings;
    reset_kind_ = settings.value(QStringLiteral("debugger/reset_kind"), reset_kind_).toInt();
    reset_mode_ = settings.value(QStringLiteral("debugger/reset_mode"), reset_mode_).toInt();
    if (std::find(std::begin(reset_kinds), std::end(reset_kinds), reset_kind_) == std::end(reset_kinds)) reset_kind_ = target_record::reset_full_soft;
    if (std::find(std::begin(reset_modes), std::end(reset_modes), reset_mode_) == std::end(reset_modes)) reset_mode_ = target_record::reset_debug_mode;

    reset_btn_ = new QToolButton(this);
    reset_btn_->setText(tr("Reset"));
    reset_btn_->setIcon(app_icon(QStringLiteral("reset")));
    reset_btn_->setIconSize(QSize(20, 20));
    reset_btn_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    reset_btn_->setAutoRaise(true);
    reset_btn_->setPopupMode(QToolButton::MenuButtonPopup);

    const auto show_choice = [this] {
        reset_btn_->setToolTip(QStringLiteral("<b>%1</b><br>%2<br>%3").arg(tr("Reset"), reset_choice_text(), tr("Restart the console. \"Reset target\" of Load uses the same choice.")));
    };
    auto* menu = new QMenu(reset_btn_);
    menu->setToolTipsVisible(true);
    const auto add = [this, menu, show_choice](QActionGroup* group, const QString& name, const QString& hint, int value, int* chosen, const QString& key) {
        auto* a = menu->addAction(name);
        a->setCheckable(true);
        a->setChecked(value == *chosen);
        if (!hint.isEmpty()) a->setToolTip(hint);
        group->addAction(a);
        connect(a, &QAction::triggered, this, [value, chosen, key, show_choice] {
            *chosen = value;
            QSettings().setValue(key, value);
            show_choice();
        });
    };
    menu->addSection(tr("Reset Type"));
    auto* kinds = new QActionGroup(menu);
    for (const int k : reset_kinds) add(kinds, reset_kind_name(k), reset_kind_hint(k), k, &reset_kind_, QStringLiteral("debugger/reset_kind"));
    menu->addSection(tr("Reset Mode"));
    auto* modes = new QActionGroup(menu);
    for (const int m : reset_modes) {
        add(modes, reset_mode_name(m), m == target_record::reset_release_mode ? tr("Without the debug agent: nothing can be loaded or debugged") : QString(), m, &reset_mode_, QStringLiteral("debugger/reset_mode"));
    }
    reset_btn_->setMenu(menu);
    show_choice();
    bar->addWidget(reset_btn_);
    connect(reset_btn_, &QToolButton::clicked, this, &debugger_window::reset_console);
}

QString debugger_window::reset_choice_text() const {
    return QStringLiteral("%1, %2").arg(reset_kind_name(reset_kind_), reset_mode_name(reset_mode_));
}

void debugger_window::reset_console() {
    if (!session_ || !ready_ || detach_ != detach_step::none || pending_load_) return;
    if (pid_ != 0) {
        const QPointer<session_api> before = session_;
        const auto running = self_path_.isEmpty() ? tr("process 0x%1").arg(pid_, 0, 16) : self_path_;
        const auto answer = QMessageBox::question(this, tr("Reset"), tr("%1 is still running. A reset ends it.\n\nRestart the console?").arg(running), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
        if (answer != QMessageBox::Yes || !before || before != session_ || !ready_ || detach_ != detach_step::none) return;
    }
    append_log(tr("-- %1, %2").arg(reset_kind_name(reset_kind_), reset_mode_name(reset_mode_)));
    set_state(tr("restarting the console..."));
    expect_restart({});
    session_->reset_into(reset_kind_, reset_mode_);
}

void debugger_window::load_symbols_beside(const QString& host_path) {
    const QFileInfo program(host_path);
    for (const auto& name : elf_names_for(host_path)) {
        const QFileInfo elf(program.dir(), name);
        if (elf != program && elf.isFile() && panel_->load_symbols(elf.absoluteFilePath())) return;
    }
    if (panel_->load_symbols(program.absoluteFilePath())) return;
    append_log(tr("-- no symbols for '%1'. Use Symbols... to pick the .elf it was built from.").arg(program.fileName()));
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
    connect(s, &session_api::tty_stream_text,          d->tty(), &console_panel::append_stream);
    connect(s, &session_api::clear_console,            d->tty(), &console_panel::clear);
    connect(d, &debugger_panel::modules_requested,          s, &session_api::refresh_modules);
    // the server sends these to every client, also what another one asked about another process
    connect(s, &session_api::modules_ready, d, [this, d](std::uint32_t pid, const QList<opentm::tm_core::dbgp::prx_info>& modules) {
        if (pid_ != 0 && pid == pid_) d->on_modules_ready(pid, modules);
    });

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
    connect(s, &session_api::threads_ready, d, [this, d](std::uint32_t pid, const QList<opentm::tm_core::dbgp::ppu_thread_info>& threads) {
        if (pid_ != 0 && pid == pid_) d->on_threads_ready(pid, threads);
    });
    connect(s, &session_api::process_list_ready, d,
            [this, s, d](QList<session_api::process_summary> processes) {
                if (detach_ == detach_step::releasing) {
                    finish_release();
                    return;
                }
                if (detach_ == detach_step::disconnecting) return;
                if (processes.isEmpty()) {
                    if (pid_ != 0) {
                        append_log(tr("-- process 0x%1 has ended").arg(pid_, 0, 16));
                        pid_ = 0;
                        d->on_session_invalidated();
                    }
                    set_state(tr("attached, no process running"));
                    if (pending_load_) {
                        const auto next = *std::exchange(pending_load_, std::nullopt);
                        refresh_buttons();
                        start_load(next);
                    }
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
        const bool back = std::exchange(restarting_, !restarting_for_.isEmpty()) && restarting_for_.isEmpty();
        refresh_buttons();
        if (back && reset_mode_ == target_record::reset_release_mode) {
            set_state(tr("connected, but there is no debug agent in Release Mode"));
            return;
        }
        set_state(tr("session ready, looking for a process"));
        ask_for_process_list();
    });
    connect(s, &session_api::debug_agent_ready, this, [this] { ask_for_process_list(); });
    connect(s, &session_api::session_invalidated, this, [this] {
        ready_ = false;
        asked_for_processes_ = false;
        pid_ = 0;
        pending_load_.reset();
        // on a DECR the link can stay up while the console restarts for a load
        if (!restarting_) panel_->set_run_to_main(false);
        refresh_buttons();
    });
    connect(s, &session_api::load_ext_reply, this, [this](std::uint32_t status) {
        restarting_ = false;
        restarting_for_.clear();
        append_log(tr("-- load: %1").arg(load_reply_text(status)));
        if (status == 0) return;
        panel_->set_run_to_main(false);
        set_state(tr("could not load: %1").arg(load_reply_text(status)));
    });
    connect(s, &session_api::connection_state_changed, this, [this](opentm::tm_core::tcp_connection::state st) {
        using state = opentm::tm_core::tcp_connection::state;
        if (st != state::disconnected && st != state::error_state) return;
        if (detach_ == detach_step::disconnecting) {
            finish_detach();
            return;
        }
        // what runs after a restart is another process, even with the same id
        ready_ = false;
        asked_for_processes_ = false;
        pid_ = 0;
        pending_load_.reset();
        panel_->on_session_invalidated();
        refresh_buttons();
        if (restarting_) {
            set_state(restarting_for_.isEmpty() ? tr("the console restarts...") : tr("the console restarts, %1 is loaded when it is back").arg(restarting_for_));
            return;
        }
        panel_->set_run_to_main(false);
        set_state(tr("not connected to %1").arg(format_target_address(target_.host, target_.port)));
    });
    connect(s, &session_api::protocol_rejected, this,
            [this](quint32, const QString& name, quint8 status) {
        if (status != 0x02) return;
        append_log(tr("!! %1 is owned by another connection. Both apps have to go through the same session server: start the target manager without --standalone, and leave background sessions on in its Preferences.").arg(name));
        set_state(tr("%1 owned by another connection").arg(name));
    });
    connect(s, &session_api::target_went_down, this, [this](const QString& why) {
        if (restarting_) return;
        set_state(tr("target down: %1").arg(why));
    });
}

} // namespace opentm::tm_ui
