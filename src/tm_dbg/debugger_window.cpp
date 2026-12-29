#include "debugger_window.h"

#include "debugger_panel.h"
#include "target_address_dialog.h"

#include <tm_session/app_settings.h>
#include <tm_session/load_reply.h>
#include <tm_session/stored_targets.h>
#include <tm_session/symbol_files.h>
#include <tm_session/target_address.h>
#include <tm_ui/app_prefs.h>
#include <tm_ui/close_question.h>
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
#include <QJsonArray>
#include <tm_session/remote_session.h>
#include <tm_session/reset_choice.h>
#include <tm_session/rpc_client.h>
#include <tm_session/server_usage.h>
#include <tm_ui/window_layout.h>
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
#include <memory>
#include <utility>

namespace opentm::tm_ui {

static constexpr int restart_limit_ms = 125000;
static constexpr int server_reply_ms  = 3000;
static constexpr int look_again_ms    = 1000;
static constexpr int no_answer_ms     = 8000;   // a console that is there answers within a second

namespace {

bool same_address(const target_record& a, const target_record& b) {
    return a.host == b.host && a.port == b.port;
}

QList<target_record> stored_targets() {
    auto settings = app_settings();
    return attachable_targets(settings);
}

// -1 if there is none; two stored targets can have the same address
int find_target(const QList<target_record>& in, const target_record& r) {
    for (int i = 0; i < in.size(); ++i) {
        if (!r.id.isEmpty() && in[i].id == r.id) return i;
    }
    for (int i = 0; i < in.size(); ++i) {
        if (same_address(in[i], r) && in[i].type == r.type) return i;
    }
    return -1;
}

QString shown_name(const target_record& r) {
    return r.name.isEmpty() || r.name == r.host ? format_target_address(r.host, r.port) : r.name;
}

QString menu_text(const target_record& r) {
    const auto address = format_target_address(r.host, r.port);
    const auto type    = r.type == opentm::tm_core::target_type::cfw_dex ? QStringLiteral("DEX") : QStringLiteral("DECR");
    auto text = shown_name(r) == address ? QStringLiteral("%1  (%2)").arg(address, type) : QStringLiteral("%1  (%2, %3)").arg(shown_name(r), address, type);
    return text.replace(QLatin1Char('&'), QLatin1String("&&"));
}

window_layout layout_in_settings(int version = 5) {
    return {QStringLiteral("debugger/geometry"), QStringLiteral("debugger/panes"), version};
}

} // namespace

debugger_window::debugger_window(const session_backend& backend, const target_record& target, const startup_request& startup, QWidget* parent) : QMainWindow(parent), backend_(backend), target_(target), startup_(startup)
{
    const bool named = !target_.host.isEmpty();   // on the command line
    choose_first_target();
    build_ui();
    // the console does not tell about the start of a program that is loaded without debugging
    if (startup_.attach_to) {
        look_again_ = new QTimer(this);
        connect(look_again_, &QTimer::timeout, this, [this] { if (is_waiting()) session_->refresh_process_list(); });
        look_again_->start(look_again_ms);
    }
    if (backend_.k != session_backend::kind::in_process) {
        attach_at_start(named);
    } else if (named || (!startup_.is_empty() && !target_.host.isEmpty())) {
        attach();
    }
    if (!startup_.is_empty() && !session_ && !asking_server_) set_state(tr("choose a console with Tools > Select Target, then attach"));
}

debugger_window::~debugger_window() = default;

void debugger_window::build_ui() {
    resize(1200, 900);

    auto* bar = addToolBar(tr("Target"));
    bar->setMovable(false);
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
    load_btn_   = button(QStringLiteral("load"), tr("Load..."), QString());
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

    auto* tools_menu = menuBar()->addMenu(tr("&Tools"));
    target_menu_ = tools_menu->addMenu(tr("Select &Target"));
    connect(tools_menu, &QMenu::aboutToShow, this, [this] {
        fill_target_menu();   // the target manager may have changed its targets
        if (can_attach()) ask_open_targets([this](bool ok) { if (ok && !open_targets_.isEmpty()) fill_target_menu(); });
    });
    fill_target_menu();

    // apart from the state, which changes all the time and would hide it
    server_warning_ = new QLabel(this);
    server_warning_->setStyleSheet(QStringLiteral("color: #b45309; font-weight: bold;"));
    server_warning_->hide();
    statusBar()->addWidget(server_warning_);

    state_ = new QLabel(tr("not attached"), this);
    statusBar()->addPermanentWidget(state_);

    connect(panel_, &debugger_panel::log_message, this, &debugger_window::append_log);
    show_target();
}

bool debugger_window::can_attach() const {
    if (detach_ != detach_step::none || asking_server_ || restarting_) return false;
    return !session_ || link_ == link_state::down;
}

void debugger_window::refresh_buttons() {
    const bool idle = detach_ == detach_step::none;
    attach_btn_->setEnabled(can_attach() && !target_.host.isEmpty());
    target_menu_->menuAction()->setEnabled(can_attach());
    detach_btn_->setEnabled(idle && session_);
    load_btn_->setEnabled(idle && session_ && ready_ && !pending_load_);
    const auto load_hint = load_btn_->isEnabled() ? QString() : QStringLiteral("<br>") + (session_ ? tr("Not possible yet: the console is not ready.") : tr("Attach to a console first."));
    load_btn_->setToolTip(QStringLiteral("<b>%1</b><br>%2%3").arg(load_btn_->text(), tr("Start a program for debugging. It stops at main() or before its first instruction."), load_hint));
    reset_btn_->setEnabled(idle && session_ && ready_ && !pending_load_);
}

// true to close at once. False also if it closes by itself as soon as the console is disconnected.
bool debugger_window::may_close() {
    // logging out ends the server anyway, and must not wait for an answer
    if (closes_when_detached_ || !backend_.start_server || qApp->isSavingSession()) return true;

    const auto* remote = qobject_cast<const remote_session*>(session_);
    const auto usage = ask_server_usage(backend_, remote && remote->is_attached() ? 1 : 0);
    auto what = decide_on_close(usage, on_close());
    // a connection that others use, or that was kept before, is not the debugger's to end
    if (!usage.consoles.isEmpty() && (usage.others > 0 || !session_)) what = close_decision::leave_running;

    if (what == close_decision::ask) {
        close_question box(usage, tr("OpenTM Debugger"), tr("the Preferences of the target manager"), this);
        const auto answer = box.ask();
        if (answer == close_question::answer::stay) return false;
        what = answer == close_question::answer::disconnect ? close_decision::end_all : close_decision::leave_running;
    }
    if (what == close_decision::leave_running) return true;

    ends_background_ = true;
    if (!session_ || usage.consoles.isEmpty()) return true;
    // the breakpoints have to be gone before the connection is
    closes_when_detached_ = true;
    if (detach_ == detach_step::none || detach_ == detach_step::asking) begin_detach(true);
    detach_disconnects_ = true;
    return false;
}

void debugger_window::closeEvent(QCloseEvent* e) {
    if (closing_) {   // asked again while the question is open
        e->ignore();
        return;
    }
    closing_ = true;
    const bool close_now = may_close();
    closing_ = false;
    if (!close_now) {
        e->ignore();
        return;
    }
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
    layout_in_settings().save(*this);
}

void debugger_window::restore_layout() {
    if (layout_in_settings().restore(*this)) return;
    // from before the TTY pane: keep that layout and put the pane beside the call stack
    if (!layout_in_settings(4).restore(*this)) return;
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

void debugger_window::show_target() {
    setWindowTitle(target_.host.isEmpty() ? tr("OpenTM Debugger") : tr("OpenTM Debugger - %1").arg(shown_name(target_)));
    refresh_buttons();
}

// The one from the command line, or the last one that was selected. The stored target also has a name and the folder for /app_home.
void debugger_window::choose_first_target() {
    if (target_.host.isEmpty()) {
        QSettings s;
        s.beginGroup(QStringLiteral("debugger/target"));
        const auto type = opentm::tm_core::target_type_from_string(s.value(QStringLiteral("type")).toString().toStdString());
        if (!type) return;
        target_.type = *type;
        target_.host = s.value(QStringLiteral("host")).toString();
        target_.port = static_cast<quint16>(s.value(QStringLiteral("port")).toUInt());
        target_.id   = s.value(QStringLiteral("id")).toString();
        target_.name = s.value(QStringLiteral("name")).toString();
    }
    const auto stored = stored_targets();
    const int  row    = find_target(stored, target_);
    if (row >= 0) target_ = stored[row];
}

void debugger_window::select_target(const target_record& r) {
    if (!can_attach()) return;
    if (session_) {   // lost, but it may still try to come back
        drop_session();
        set_state(tr("not attached"));
    }
    target_ = r;
    const auto type = opentm::tm_core::target_type_string(r.type);
    QSettings s;
    s.beginGroup(QStringLiteral("debugger/target"));
    s.setValue(QStringLiteral("id"),   r.id);
    s.setValue(QStringLiteral("name"), r.name);
    s.setValue(QStringLiteral("host"), r.host);
    s.setValue(QStringLiteral("port"), r.port);
    s.setValue(QStringLiteral("type"), QString::fromLatin1(type.data(), static_cast<qsizetype>(type.size())));
    show_target();
}

void debugger_window::ask_for_address() {
    target_address_dialog dlg(this);
    if (dlg.exec() != QDialog::Accepted) return;
    const auto r = dlg.target();
    if (!r) return;
    const auto stored = stored_targets();
    const int  row    = find_target(stored, *r);
    select_target(row >= 0 ? stored[row] : *r);
}

void debugger_window::fill_target_menu() {
    target_menu_->clear();
    delete target_group_;
    target_group_ = new QActionGroup(this);

    auto shown = stored_targets();
    const auto add = [this](const target_record& r, bool selected) {
        auto* a = target_menu_->addAction(menu_text(r), this, [this, r] { select_target(r); });
        a->setCheckable(true);
        a->setChecked(selected);
        target_group_->addAction(a);
    };
    if (shown.isEmpty()) target_menu_->addAction(tr("No targets in the target manager"))->setEnabled(false);
    int current = target_.host.isEmpty() ? -1 : find_target(shown, target_);
    for (int i = 0; i < shown.size(); ++i) add(shown[i], i == current);

    bool first = true;
    for (const auto& r : open_targets_) {
        if (std::any_of(shown.cbegin(), shown.cend(), [&](const target_record& s) { return same_address(s, r); })) continue;
        if (std::exchange(first, false)) target_menu_->addSection(tr("Open on the session server"));
        const bool selected = current < 0 && find_target({r}, target_) == 0 && !target_.host.isEmpty();
        add(r, selected);
        shown << r;
        if (selected) current = static_cast<int>(shown.size()) - 1;
    }
    target_menu_->addSeparator();
    if (current < 0 && !target_.host.isEmpty()) add(target_, true);
    target_menu_->addAction(tr("&Other Address..."), this, &debugger_window::ask_for_address);
}

void debugger_window::ask_open_targets(std::function<void(bool ok)> done) {
    if (backend_.k == session_backend::kind::in_process) {
        done(true);
        return;
    }
    open_targets_.clear();   // without an answer, nothing is known about it
    auto* probe = new rpc_client(this);
    const bool ok = (backend_.k == session_backend::kind::remote_local) ? probe->connect_local(backend_.local_name) : probe->connect_tcp(backend_.host, backend_.port);
    if (!ok) {
        probe->deleteLater();
        done(false);
        return;
    }
    // one answer, or none in time
    const auto finish = std::make_shared<std::function<void(bool, const QJsonObject&)>>([this, probe, done = std::move(done), answered = false](bool called, const QJsonObject& reply) mutable {
        if (std::exchange(answered, true)) return;
        probe->deleteLater();
        if (called) {
            open_targets_.clear();   // another question may have been answered meanwhile
            for (const auto& v : reply.value(QStringLiteral("targets")).toArray()) {
                const auto o = v.toObject();
                target_record r;
                r.id   = o.value(QStringLiteral("target")).toString();
                r.name = o.value(QStringLiteral("name")).toString();
                r.host = o.value(QStringLiteral("host")).toString();
                r.port = static_cast<quint16>(o.value(QStringLiteral("port")).toInt());
                r.file_server_dir = o.value(QStringLiteral("serve_dir")).toString();
                if (const auto t = opentm::tm_core::target_type_from_string(o.value(QStringLiteral("type")).toString().toStdString())) r.type = *t;
                open_targets_ << r;
            }
        }
        done(called);
    });
    QTimer::singleShot(server_reply_ms, probe, [finish] { (*finish)(false, {}); });
    probe->call(QStringLiteral("target.list"), {}, [finish](bool called, const QJsonObject& reply, const QString&) { (*finish)(called, reply); });
}

// attaches to the target from the command line, or to the only console that is open
void debugger_window::attach_at_start(bool named) {
    asking_server_ = true;
    refresh_buttons();
    ask_open_targets([this, named](bool ok) {
        asking_server_ = false;
        if (!ok) {
            append_log(tr("-- could not ask the session server what it has open"));
        } else if (!open_targets_.isEmpty()) {
            append_log(tr("-- %1 console(s) open on the server").arg(open_targets_.size()));
        } else {
            append_log(named || !target_.host.isEmpty() ? tr("-- the session server has no console open yet")
                                                        : tr("-- the session server has no console open. Choose one with Tools > Select Target."));
        }
        const bool only_one = !named && ok && open_targets_.size() == 1;   // nothing to choose
        if (only_one) {
            const auto stored = stored_targets();
            const int  row    = find_target(stored, open_targets_.front());
            target_ = row >= 0 ? stored[row] : open_targets_.front();
        }
        show_target();
        fill_target_menu();
        if (named || only_one || (!startup_.is_empty() && !target_.host.isEmpty())) open_session();
        else if (!startup_.is_empty()) set_state(tr("choose a console with Tools > Select Target, then attach"));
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
    link_  = link_state::none;
    ready_ = false;
    asked_for_processes_ = false;
    pid_ = 0;
    other_pid_ = 0;
    detach_ = detach_step::none;
    pending_load_.reset();
    restarting_ = false;
    restarting_for_.clear();
    panel_->set_run_to_main(false);
    panel_->on_session_invalidated();
    refresh_buttons();
}

void debugger_window::attach() {
    if (!can_attach() || target_.host.isEmpty()) return;
    if (backend_.k == session_backend::kind::in_process) {
        open_session();
        return;
    }
    asking_server_ = true;
    refresh_buttons();
    set_state(tr("attaching to %1...").arg(format_target_address(target_.host, target_.port)));
    ask_open_targets([this](bool) {
        asking_server_ = false;
        open_session();
    });
}

void debugger_window::open_session() {
    // attaching sends the directory along, which would reset the one another program chose
    for (const auto& r : std::as_const(open_targets_)) {
        if (same_address(r, target_) && !r.file_server_dir.isEmpty()) target_.file_server_dir = r.file_server_dir;
    }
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
        refresh_buttons();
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
    link_ = link_state::connecting;
    wire_session();
    session_->set_target(target_);
    session_->connect_to_target();
    set_state(tr("attaching to %1...").arg(host));
    QTimer::singleShot(no_answer_ms, session_, [this, host] {
        if (link_ != link_state::connecting || ready_ || detach_ != detach_step::none) return;
        set_state(tr("%1 does not answer - is another tool connected to it?").arg(host));
        append_log(tr("!! %1 does not answer. It takes one tool at a time: disconnect others, such as the Target Manager of the SDK. If the console is off, turn it on.").arg(host));
    });

    if (session_->is_session_ready()) {
        link_  = link_state::up;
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
    startup_ = {};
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
    if (closes_when_detached_) {
        close();
        return;
    }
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

    program_to_load p;
    p.path       = r.path;
    p.host_file  = r.is_device_path ? QString() : r.path;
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

    request_load(p);
}

void debugger_window::load_from_command_line() {
    if (!startup_.load || !session_ || !ready_ || detach_ != detach_step::none || pending_load_) return;
    const auto wanted = *std::exchange(startup_.load, std::nullopt);
    program_to_load p;
    p.path        = wanted.path;
    p.host_file   = wanted.host_file;
    p.serve_dir   = wanted.serve_dir;
    p.run_to_main = !wanted.stop_at_entry;
    p.options     = target_.load;
    p.options.arguments           = wanted.arguments;
    p.options.reset_target        = wanted.reset;
    p.options.reset_kind          = reset_kind_;
    p.options.reset_mode          = reset_mode_;
    p.options.enable_debug_module = true;
    p.options.disable_ppu_debug   = false;
    request_load(p);
}

QString debugger_window::running_name() const {
    const auto& path = pid_ != 0 ? self_path_ : other_path_;
    return path.isEmpty() ? tr("process 0x%1").arg(running_pid(), 0, 16) : path;
}

void debugger_window::request_load(const program_to_load& p) {
    const QPointer<session_api> before = session_;
    const auto still_there = [&] { return before && before == session_ && ready_ && detach_ == detach_step::none; };

    if (p.options.reset_target && reset_mode_ == target_record::reset_release_mode) {
        append_log(tr("!! not loaded: the console has no debug agent in Release Mode. Choose another mode at the reset button."));
        set_state(tr("not loaded, Release Mode cannot debug"));
        return;
    }
    if (!p.host_file.isEmpty() && !QFileInfo(p.host_file).isFile()) {
        append_log(tr("!! there is no file '%1'").arg(p.host_file));
        set_state(tr("not loaded, no such file"));
        return;
    }
    if (running_pid() == 0) {
        start_load(p);
        return;
    }

    const auto answer = QMessageBox::question(this, tr("Load"), tr("%1 is still running. The console runs one program at a time.\n\nEnd it and load the new one?").arg(running_name()),
                                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
    if (answer != QMessageBox::Yes || !still_there()) return;
    if (running_pid() == 0) {   // ended by itself meanwhile
        start_load(p);
        return;
    }
    const auto pid = running_pid();
    pending_load_ = p;
    refresh_buttons();
    set_state(tr("ending process 0x%1...").arg(pid, 0, 16));
    session_->terminate_process(pid);
    QTimer::singleShot(10000, session_, [this, pid] {
        if (!pending_load_ || running_pid() != pid) return;
        pending_load_.reset();
        refresh_buttons();
        append_log(tr("!! process 0x%1 did not end, nothing loaded").arg(pid, 0, 16));
        set_state(pid_ != 0 ? tr("attached to pid 0x%1").arg(pid, 0, 16) : tr("not loaded"));
    });
}

void debugger_window::start_load(const program_to_load& p) {
    startup_ = {};   // what starts now is the program to debug
    other_pid_ = 0;
    if (!p.serve_dir.isEmpty()) {
        target_.file_server_dir = p.serve_dir;
        session_->set_file_serving_dir(p.serve_dir);
    }
    panel_->clear_symbols();   // those of the last program would name the wrong things
    if (!p.host_file.isEmpty()) load_symbols_beside(p.host_file);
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
        refresh_buttons();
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
    if (running_pid() != 0) {
        const QPointer<session_api> before = session_;
        const auto answer = QMessageBox::question(this, tr("Reset"), tr("%1 is still running. A reset ends it.\n\nRestart the console?").arg(running_name()), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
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

    connect(s, &session_api::log_message, this, [this](const QString& line) {
        if (is_waiting() && line.contains(QLatin1String("KE:"))) return;   // the list that is asked for again and again
        append_log(line);
    });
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
                const auto other_before = std::exchange(other_pid_, 0);
                if (processes.isEmpty()) {
                    if (pid_ != 0) {
                        append_log(tr("-- process 0x%1 has ended").arg(pid_, 0, 16));
                        pid_ = 0;
                        d->on_session_invalidated();
                    }
                    set_state(startup_.attach_to ? tr("waiting for %1 to start").arg(startup_.attach_to->text()) : tr("attached, no process running"));
                    if (pending_load_) {
                        const auto next = *std::exchange(pending_load_, std::nullopt);
                        refresh_buttons();
                        start_load(next);
                    } else {
                        load_from_command_line();
                    }
                    return;
                }
                // the list comes again whenever a process starts or ends, or another client asks
                for (const auto& p : processes) {
                    if (p.pid == pid_) return;
                }
                auto chosen = processes.cbegin();
                if (startup_.attach_to) {
                    chosen = std::find_if(processes.cbegin(), processes.cend(), [this](const auto& p) { return startup_.attach_to->fits(p.pid, QString::fromStdString(p.info.self_path)); });
                    if (chosen == processes.cend()) {
                        if (pid_ != 0) {
                            append_log(tr("-- process 0x%1 has ended").arg(pid_, 0, 16));
                            pid_ = 0;
                            d->on_session_invalidated();
                        }
                        other_pid_  = processes.front().pid;
                        other_path_ = QString::fromStdString(processes.front().info.self_path);
                        if (other_pid_ != other_before) append_log(tr("-- waiting for %1, now %2 is running").arg(startup_.attach_to->text(), running_name()));
                        set_state(tr("waiting for %1 to start").arg(startup_.attach_to->text()));
                        return;
                    }
                }
                const auto pid = chosen->pid;
                pid_ = pid;
                s->debug_set_process(pid);
                s->refresh_threads(pid);
                d->on_process_ready(pid, chosen->info);
                self_path_ = QString::fromStdString(chosen->info.self_path);
                try_symbols_for(self_path_);
                d->setEnabled(true);
                set_state(tr("attached to pid 0x%1").arg(pid, 0, 16));
                // it asks about the running program, which must not happen inside this handler
                if (startup_.load) QTimer::singleShot(0, s, [this] { load_from_command_line(); });
            });

    connect(s, &session_api::session_ready, this, [this](std::uint16_t, std::uint16_t) {
        link_  = link_state::up;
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
        other_pid_ = 0;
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
        if (st == state::ready && link_ != link_state::up) {
            link_ = link_state::up;
            refresh_buttons();
        }
        // it stays lost while the session tries again by itself, so that a new attempt by hand is possible
        if (st != state::disconnected && st != state::error_state) return;
        if (detach_ == detach_step::disconnecting) {
            finish_detach();
            return;
        }
        link_  = link_state::down;
        // what runs after a restart is another process, even with the same id
        ready_ = false;
        asked_for_processes_ = false;
        pid_ = 0;
        other_pid_ = 0;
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
