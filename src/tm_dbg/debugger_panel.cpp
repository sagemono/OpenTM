#include "debugger_panel.h"
#include "source_panel.h"

#include <tm_ui/icons.h>
#include <tm_ui/panels/console_panel.h>

#include <QAbstractItemView>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QToolButton>
#include <QShortcut>
#include <QDockWidget>
#include <QSettings>
#include <QSizePolicy>
#include <QToolBar>

#include <algorithm>
#include <utility>
#include <QSplitter>
#include <QStringList>
#include <QComboBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace opentm::tm_ui {

namespace {

constexpr quint32 kCodeWindow = 0x200;
constexpr quint32 stack_window = 0x800; // enough?
constexpr quint32 memory_window = 0x200;

QString hex64(quint64 v) {
    return QStringLiteral("0x%1").arg(v, 16, 16, QChar('0'));
}

QString hex_short(quint64 v) {
    return QStringLiteral("0x%1").arg(v, 8, 16, QChar('0'));
}

enum code_column { col_marker = 0, col_address, col_opcode, col_text, col_symbol, col_source };

QString decode_cr(std::uint32_t cr) {
    QStringList fields;
    for (int i = 0; i < 8; ++i) {
        const auto f = (cr >> (28 - 4 * i)) & 0xfu;
        QString flags;
        if (f & 0x8u) flags += QStringLiteral("LT");
        if (f & 0x4u) flags += QStringLiteral("GT");
        if (f & 0x2u) flags += QStringLiteral("EQ");
        if (f & 0x1u) flags += QStringLiteral("SO");
        fields << QStringLiteral("cr%1=%2").arg(i).arg(flags);
    }
    return fields.join(QLatin1Char(' '));
}

constexpr std::uint32_t thread_state_stop = 6;

} // namespace

debugger_panel::debugger_panel(QWidget* parent) : QWidget(parent) {
    hide();
    build_ui();
    refresh_actions();
}

void debugger_panel::add_pane(const QString& title, const QString& id, QWidget* body, Qt::DockWidgetArea area)
{
    panes_.append(pane_spec{title, id, body, area});
}

void debugger_panel::build_ui() {
    const auto mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);

    auto* bar = new QToolBar(tr("Run"), this);
    toolbar_ = bar;
    bar->setObjectName(QStringLiteral("run_toolbar"));
    bar->setMovable(false);
    bar->addWidget(new QLabel(tr("Address "), this));

    address_edit_ = new QLineEdit(this);
    address_edit_->setPlaceholderText(tr("0x10700 or main"));
    address_edit_->setToolTip(tr("Type an address in hex or the name of a function and press Enter to see it. The program does not move."));
    address_edit_->setMaximumWidth(180);
    bar->addWidget(address_edit_);

    bar->addSeparator();

    // the text is not shown, but screen readers use it
    const auto button = [this, bar](const QString& icon, const QString& name, const QString& what, const QKeySequence& keys = {}) {
        auto* b = new QToolButton(this);
        b->setText(name);
        b->setIcon(app_icon(icon));
        b->setIconSize(QSize(20, 20));
        b->setToolButtonStyle(Qt::ToolButtonIconOnly);
        b->setAutoRaise(true);
        b->setToolTip(QStringLiteral("<b>%1</b>%2<br>%3").arg(name, keys.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(keys.toString(QKeySequence::NativeText)), what));
        bar->addWidget(b);
        return b;
    };
    // for the whole program, so that it works in a pane that floats as well
    const auto shortcut = [bar](QToolButton* b, const QKeySequence& keys) {
        auto* s = new QShortcut(keys, bar);
        s->setContext(Qt::ApplicationShortcut);
        connect(s, &QShortcut::activated, b, &QToolButton::click);
    };
    const QKeySequence f5(Qt::Key_F5), f10(Qt::Key_F10), f11(Qt::Key_F11), shift_f11(Qt::SHIFT | Qt::Key_F11);
    resume_btn_    = button(QStringLiteral("resume"), tr("Resume"), tr("Let the program run on"), f5);
    halt_btn_      = button(QStringLiteral("halt"), tr("Halt"), tr("Stop the program where it is"));
    bar->addSeparator();
    step_over_btn_ = button(QStringLiteral("step-over"), tr("Step Over"), tr("Run to the next line, through the functions it calls"), f10);
    step_into_btn_ = button(QStringLiteral("step-into"), tr("Step Into"), tr("Run to the next line or into a function of this one that has a source file"), f11);
    step_out_btn_  = button(QStringLiteral("step-out"), tr("Step Out"), tr("Run until this function returns"), shift_f11);
    shortcut(resume_btn_, f5);
    shortcut(step_over_btn_, f10);
    shortcut(step_into_btn_, f11);
    shortcut(step_out_btn_, shift_f11);
    step_by_ = new QComboBox(this);
    step_by_->addItem(tr("by source line"));
    step_by_->addItem(tr("by instruction"));
    step_by_->setToolTip(tr("What Step Into and Step Over do at a time. Where there is no source line they go by instruction anyway."));
    step_by_->setCurrentIndex(QSettings().value(QStringLiteral("debugger/step_by_instruction")).toBool() ? 1 : 0);
    connect(step_by_, &QComboBox::activated, this, [](int row) { QSettings().setValue(QStringLiteral("debugger/step_by_instruction"), row == 1); });
    bar->addWidget(new QLabel(tr(" Step "), this));
    bar->addWidget(step_by_);

    bar->addSeparator();
    // F9 belongs to the panes, as it is for the one the cursor is in
    bp_btn_ = button(QStringLiteral("breakpoint"), tr("Toggle Breakpoint"), tr("Set or remove a breakpoint at the selected instruction"), QKeySequence(Qt::Key_F9));

    auto* spacer = new QWidget(this);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(spacer);
    status_ = new QLabel(this);
    bar->addWidget(status_);

    code_view_ = new QTreeWidget(this);
    code_view_->setRootIsDecorated(false);
    code_view_->setUniformRowHeights(true);
    code_view_->setFont(mono);
    code_view_->setColumnCount(6);
    code_view_->setHeaderLabels({QString(), tr("Address"), tr("Opcode"),
                                 tr("Disassembly"), tr("Function"), tr("Source")});
    code_view_->header()->setStretchLastSection(true);
    code_view_->setColumnWidth(col_marker, 28);
    code_view_->setColumnWidth(col_address, 150);
    code_view_->setColumnWidth(col_opcode, 90);
    code_view_->setColumnWidth(col_text, 200);
    code_view_->setColumnWidth(col_symbol, 160);

    auto* bp_key = new QShortcut(Qt::Key_F9, code_view_);
    bp_key->setContext(Qt::WidgetShortcut);
    connect(bp_key, &QShortcut::activated, this, &debugger_panel::toggle_breakpoint_here);

    source_ = new source_panel(this);
    add_pane(tr("Source"), QStringLiteral("pane_source"), source_, Qt::TopDockWidgetArea);
    connect(source_, &source_panel::file_shown, this, &debugger_panel::refresh_source);
    connect(source_, &source_panel::breakpoint_toggled, this, &debugger_panel::toggle_breakpoint_at_line);

    regs_view_ = new QTableWidget(this);
    regs_view_->setFont(mono);
    regs_view_->setColumnCount(2);
    regs_view_->setHorizontalHeaderLabels({tr("Register"), tr("Value")});
    regs_view_->verticalHeader()->setVisible(false);
    regs_view_->horizontalHeader()->setStretchLastSection(true);
    regs_view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    add_pane(tr("Registers"), QStringLiteral("pane_registers"), regs_view_, Qt::RightDockWidgetArea);

    stack_view_ = new QTreeWidget(this);
    stack_view_->setRootIsDecorated(false);
    stack_view_->setFont(mono);
    stack_view_->setColumnCount(5);
    stack_view_->setHeaderLabels({tr("#"), tr("Address"), tr("Function"), tr("Source"), tr("Frame")});
    add_pane(tr("Callstack"), QStringLiteral("pane_callstack"), stack_view_, Qt::BottomDockWidgetArea);

    threads_view_ = new QTreeWidget(this);
    threads_view_->setRootIsDecorated(false);
    threads_view_->setColumnCount(5);
    threads_view_->setHeaderLabels({tr("Thread"), tr("State"), tr("Name"), tr("Priority"), tr("Stack")});
    add_pane(tr("Threads"), QStringLiteral("pane_threads"), threads_view_, Qt::BottomDockWidgetArea);

    modules_view_ = new QTreeWidget(this);
    modules_view_->setRootIsDecorated(false);
    modules_view_->setColumnCount(5);
    modules_view_->setHeaderLabels({tr("Module"), tr("Attrib"), tr("Start"), tr("Stop"), tr("Size")});
    add_pane(tr("Modules"), QStringLiteral("pane_modules"), modules_view_, Qt::BottomDockWidgetArea);

    process_view_ = new QTreeWidget(this);
    process_view_->setRootIsDecorated(false);
    process_view_->setColumnCount(2);
    process_view_->setHeaderLabels({tr("Property"), tr("Value")});
    add_pane(tr("Process"), QStringLiteral("pane_process"),
                                  process_view_, Qt::BottomDockWidgetArea);

    auto* memory_page = new QWidget(this);
    auto* memory_layout = new QVBoxLayout(memory_page);
    memory_layout->setContentsMargins(2, 2, 2, 2);
    auto* memory_bar = new QHBoxLayout;
    memory_bar->addWidget(new QLabel(tr("Address"), memory_page));
    memory_edit_ = new QLineEdit(memory_page);
    memory_edit_->setPlaceholderText(QStringLiteral("0xd0100000"));
    memory_bar->addWidget(memory_edit_);
    auto* memory_go = new QPushButton(tr("Show"), memory_page);
    memory_bar->addWidget(memory_go);
    memory_layout->addLayout(memory_bar);

    memory_view_ = new QTreeWidget(memory_page);
    memory_view_->setRootIsDecorated(false);
    memory_view_->setUniformRowHeights(true);
    memory_view_->setFont(mono);
    memory_view_->setColumnCount(3);
    memory_view_->setHeaderLabels({tr("Address"), tr("Hex"), tr("ASCII")});
    memory_layout->addWidget(memory_view_, 1);
    add_pane(tr("Memory"), QStringLiteral("pane_memory"), memory_page, Qt::RightDockWidgetArea);

    auto* bp_page = new QWidget(this);
    auto* bp_layout = new QVBoxLayout(bp_page);
    bp_layout->setContentsMargins(2, 2, 2, 2);

    bp_view_ = new QTreeWidget(bp_page);
    bp_view_->setRootIsDecorated(false);
    bp_view_->setFont(mono);
    bp_view_->setColumnCount(2);
    bp_view_->setHeaderLabels({tr("Address"), tr("Function")});
    bp_layout->addWidget(bp_view_, 1);

    auto* bp_bar = new QHBoxLayout;
    auto* bp_remove = new QPushButton(tr("Remove"), bp_page);
    auto* bp_remove_all = new QPushButton(tr("Remove All"), bp_page);
    bp_bar->addWidget(bp_remove);
    bp_bar->addWidget(bp_remove_all);
    bp_bar->addStretch(1);
    bp_edit_ = new QLineEdit(bp_page);
    bp_edit_->setPlaceholderText(QStringLiteral("0x48564"));
    bp_edit_->setMaximumWidth(140);
    bp_bar->addWidget(bp_edit_);
    auto* bp_clear_at = new QPushButton(tr("Clear at Address"), bp_page);
    bp_bar->addWidget(bp_clear_at);
    bp_layout->addLayout(bp_bar);

    auto* watch_bar = new QHBoxLayout;
    watch_bar->addWidget(new QLabel(tr("Watch 8 bytes at"), bp_page));
    watch_edit_ = new QLineEdit(bp_page);
    watch_edit_->setPlaceholderText(QStringLiteral("0xd0100000"));
    watch_edit_->setMaximumWidth(140);
    watch_bar->addWidget(watch_edit_);
    watch_access_ = new QComboBox(bp_page);
    watch_access_->addItem(tr("write"), opentm::tm_core::dbgp::watch_write);
    watch_access_->addItem(tr("read"), opentm::tm_core::dbgp::watch_read);
    watch_access_->addItem(tr("read or write"), opentm::tm_core::dbgp::watch_access);
    watch_bar->addWidget(watch_access_);
    auto* watch_set = new QPushButton(tr("Set Watchpoint"), bp_page);
    watch_bar->addWidget(watch_set);
    watch_bar->addStretch(1);
    bp_layout->addLayout(watch_bar);
    connect(watch_set, &QPushButton::clicked, this, &debugger_panel::set_typed_watchpoint);
    connect(watch_edit_, &QLineEdit::returnPressed, this, &debugger_panel::set_typed_watchpoint);

    add_pane(tr("Breakpoints"), QStringLiteral("pane_breakpoints"), bp_page,
             Qt::BottomDockWidgetArea);

    connect(bp_remove, &QPushButton::clicked, this, &debugger_panel::remove_selected_breakpoint);
    connect(bp_remove_all, &QPushButton::clicked, this, &debugger_panel::remove_all_breakpoints);
    connect(bp_clear_at, &QPushButton::clicked, this, &debugger_panel::clear_typed_breakpoint);
    connect(bp_edit_, &QLineEdit::returnPressed, this, &debugger_panel::clear_typed_breakpoint);
    connect(bp_view_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem*, int) { breakpoint_activated(); });

    tty_ = new console_panel(this);
    // the tab from last time; what a program prints is of more interest here than the rest
    if (!tty_->show_channel(QSettings().value(QStringLiteral("debugger/tty_channel")).toString())) tty_->show_channel(program_channel_name());
    connect(tty_, &console_panel::channel_changed, this, [](const QString& name) {
        QSettings().setValue(QStringLiteral("debugger/tty_channel"), name);
    });
    add_pane(tr("TTY"), QStringLiteral("pane_tty"), tty_, Qt::BottomDockWidgetArea);

    log_view_ = new QPlainTextEdit(this);
    log_view_->setReadOnly(true);
    log_view_->setMaximumBlockCount(5000);
    add_pane(tr("Log"), QStringLiteral("pane_log"), log_view_, Qt::BottomDockWidgetArea);

    connect(memory_go, &QPushButton::clicked, this, &debugger_panel::go_to_memory);
    connect(memory_edit_, &QLineEdit::returnPressed, this, &debugger_panel::go_to_memory);
    connect(stack_view_, &QTreeWidget::itemSelectionChanged, this, &debugger_panel::stack_frame_activated);
    connect(address_edit_, &QLineEdit::returnPressed, this, &debugger_panel::go_to_address);
    connect(resume_btn_, &QToolButton::clicked, this, &debugger_panel::do_resume);
    connect(halt_btn_, &QToolButton::clicked, this, &debugger_panel::do_halt);
    connect(step_into_btn_, &QToolButton::clicked, this, &debugger_panel::step_into);
    connect(step_over_btn_, &QToolButton::clicked, this, &debugger_panel::step_over);
    connect(step_out_btn_, &QToolButton::clicked, this, &debugger_panel::step_out);
    connect(bp_btn_, &QToolButton::clicked, this, &debugger_panel::toggle_breakpoint_here);
    connect(code_view_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem*, int) { toggle_breakpoint_here(); });
    connect(regs_view_, &QTableWidget::cellDoubleClicked, this, &debugger_panel::edit_register);
    connect(code_view_, &QTreeWidget::itemSelectionChanged, this, &debugger_panel::refresh_actions);
    connect(threads_view_, &QTreeWidget::itemSelectionChanged, this, &debugger_panel::thread_selected);

}

QWidget* debugger_panel::code_widget() const { return code_view_; }

void debugger_panel::refresh_breakpoints() {
    if (!bp_view_) return;
    refresh_source();
    bp_view_->clear();
    auto sorted = breakpoints_.values();
    std::sort(sorted.begin(), sorted.end());
    for (auto address : sorted) {
        auto* item = new QTreeWidgetItem(bp_view_);
        item->setData(0, Qt::UserRole, QVariant::fromValue<qulonglong>(address));
        item->setText(0, hex64(address));
        item->setText(1, symbol_for(address));
    }
    if (watch_mode_ != 0) {
        auto* item = new QTreeWidgetItem(bp_view_);
        item->setData(0, Qt::UserRole, QVariant::fromValue<qulonglong>(watch_address_));
        item->setData(1, Qt::UserRole, true);
        item->setText(0, hex64(watch_address_));
        item->setText(1, tr("watchpoint, %1").arg(watch_access_->itemText(watch_access_->findData(watch_mode_))));
    }
    for (int c = 0; c < bp_view_->columnCount(); ++c) bp_view_->resizeColumnToContents(c);
}

void debugger_panel::remove_selected_breakpoint() {
    const auto* item = bp_view_->currentItem();
    if (!item) return;
    if (item->data(1, Qt::UserRole).toBool()) {
        emit watchpoint_clear_requested();
        return;
    }
    bool ok = false;
    const auto address = item->data(0, Qt::UserRole).toULongLong(&ok);
    if (ok && address != 0) emit breakpoint_clear_requested(address);
}

void debugger_panel::remove_all_breakpoints() {
    const auto all = breakpoints_;
    for (auto address : all) emit breakpoint_clear_requested(address);
    if (watch_mode_ != 0) emit watchpoint_clear_requested();
}

void debugger_panel::set_typed_watchpoint() {
    auto text = watch_edit_->text().trimmed();
    if (text.isEmpty()) return;
    if (text.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) text = text.mid(2);
    bool ok = false;
    const auto address = text.toULongLong(&ok, 16);
    if (!ok) {
        emit log_message(tr("!! debugger: '%1' is not a hex address").arg(watch_edit_->text()));
        return;
    }
    emit watchpoint_set_requested(address, watch_access_->currentData().toUInt());
    watch_edit_->clear();
}

void debugger_panel::on_watchpoint_changed(quint64 address, quint32 mode, quint32 status) {
    if (status != 0) {
        emit log_message(tr("    !! debugger: watchpoint at %1 refused (0x%2)").arg(hex64(address)).arg(status, 8, 16, QChar('0')));
        if (mode != 0) return;   // the one before it is still there
    }
    watch_address_ = address;
    watch_mode_    = mode;
    refresh_breakpoints();
}

void debugger_panel::clear_typed_breakpoint() {
    auto text = bp_edit_->text().trimmed();
    if (text.isEmpty()) return;
    if (text.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) text = text.mid(2);
    bool ok = false;
    const auto address = text.toULongLong(&ok, 16);
    if (!ok) {
        emit log_message(tr("!! debugger: '%1' is not a hex address").arg(bp_edit_->text()));
        return;
    }
    emit log_message(tr("-- clearing any breakpoint at %1").arg(hex64(address)));
    emit breakpoint_clear_requested(address);
    bp_edit_->clear();
}

void debugger_panel::breakpoint_activated() {
    const auto* item = bp_view_->currentItem();
    if (!item) return;
    bool ok = false;
    const auto address = item->data(0, Qt::UserRole).toULongLong(&ok);
    if (!ok || address == 0) return;
    if (item->data(1, Qt::UserRole).toBool()) {
        memory_edit_->setText(hex64(address));
        go_to_memory();
        return;
    }
    show_code_at(address);
}

void debugger_panel::append_log_line(const QString& line) {
    if (log_view_) log_view_->appendPlainText(line);
}

void debugger_panel::set_supported(bool on, const QString& why) {
    supported_ = on;
    if (!on && !why.isEmpty()) status_->setText(why);
    refresh_actions();
}

void debugger_panel::refresh_actions() {
    const bool live = supported_;
    const bool have_pc      = live && have_regs_ && !running_;
    const bool have_threads = live && !process_threads().isEmpty();

    resume_btn_->setEnabled(have_threads && !running_);
    halt_btn_->setEnabled(have_threads || (live && thread_id_ != 0));
    step_into_btn_->setEnabled(have_pc);
    step_over_btn_->setEnabled(have_pc);
    step_out_btn_->setEnabled(have_pc && has_symbols());
    bp_btn_->setEnabled(live && selected_address() != 0);
    address_edit_->setEnabled(live);

    if (!supported_) return;
    if (running_) {
        status_->setText(tr("running"));
    } else if (stopped_) {
        const auto named = symbol_for(pc_);
        status_->setText(named.isEmpty() ? tr("stopped at %1  thread %2").arg(hex64(pc_), hex_short(thread_id_)) : tr("stopped in %1  (%2)  thread %3").arg(named, hex64(pc_), hex_short(thread_id_)));
    } else if (have_regs_) {
        status_->setText(tr("thread %1 at %2").arg(hex_short(thread_id_), hex64(pc_)));
    } else if (thread_id_ != 0) {
        status_->setText(tr("thread %1 selected").arg(hex_short(thread_id_)));
    } else {
        status_->setText(tr("pick a thread"));
    }
}

quint64 debugger_panel::selected_address() const {
    const auto* item = code_view_->currentItem();
    if (!item) return 0;
    bool ok = false;
    const auto v = item->data(col_address, Qt::UserRole).toULongLong(&ok);
    return ok ? v : 0;
}

void debugger_panel::go_to_address() {
    auto text = address_edit_->text().trimmed();
    if (text.isEmpty()) return;

    // a name first, as "add" is a hex number as well
    const auto named = opentm::tm_core::functions_named(symbols_, text.toStdString());
    if (!named.empty()) {
        if (named.size() > 1) {
            QStringList others;
            for (std::size_t i = 1; i < named.size() && i < 10; ++i) others << QStringLiteral("%1 (%2)").arg(QString::fromStdString(named[i]->name), hex64(named[i]->address));
            emit log_message(tr("-- %1 functions are called '%2'. This is %3, the others: %4%5").arg(named.size()).arg(text, QString::fromStdString(named[0]->name), others.join(QStringLiteral(", ")), named.size() > 10 ? QStringLiteral(", ...") : QString()));
        }
        show_code_at(named[0]->address);
        return;
    }

    bool ok = false;
    const auto digits = text.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? text.mid(2) : text;
    const auto address = digits.toULongLong(&ok, 16);
    if (!ok) {
        emit log_message(has_symbols() ? tr("!! debugger: '%1' is neither a function nor a hex address").arg(text) : tr("!! debugger: '%1' is not a hex address, and there are no symbols to look for a function").arg(text));
        return;
    }
    show_code_at(address & ~quint64{3});
}

void debugger_panel::request_disassembly(quint64 address) {
    emit memory_requested(address, kCodeWindow);
}

void debugger_panel::show_source_at(quint64 address) {
    const auto at = lines_.find(address);
    if (at) source_->show_line(QString::fromStdString(at->file), static_cast<int>(at->line));
}

// the marks of the file that is shown, and where the program stands
void debugger_panel::refresh_source() {
    const auto here = stopped_ || (have_regs_ && !running_) ? lines_.find(pc_) : std::nullopt;
    source_->set_current(here ? QString::fromStdString(here->file) : QString(), here ? static_cast<int>(here->line) : 0);

    const auto file = source_->file().toStdString();
    QSet<int> code, stops;
    for (auto line : sources_.lines_with_code(file)) code.insert(static_cast<int>(line));
    for (auto address : breakpoints_) {
        const auto at = lines_.find(address);
        if (at && at->file == file) stops.insert(static_cast<int>(at->line));
    }
    source_->set_marks(code, stops);
}

void debugger_panel::toggle_breakpoint_at_line(const QString& file, int line) {
    if (!supported_ || process_threads().isEmpty()) {
        emit log_message(tr("-- no program is loaded, so there is nothing to set a breakpoint in"));
        return;
    }
    QList<quint64> there;
    for (auto address : breakpoints_) {
        const auto at = lines_.find(address);
        if (at && QString::fromStdString(at->file) == file && static_cast<int>(at->line) == line) there.append(address);
    }
    if (!there.isEmpty()) {
        for (auto address : there) emit breakpoint_clear_requested(address);
        return;
    }
    const auto place = sources_.place_for(file.toStdString(), static_cast<std::uint32_t>(line));
    if (!place) {
        emit log_message(tr("-- there is no code at or after line %1").arg(line));
        return;
    }
    if (static_cast<int>(place->line) != line) emit log_message(tr("-- line %1 has no code, taking line %2").arg(line).arg(place->line));
    for (auto address : place->addresses) {
        if (!breakpoints_.contains(address)) emit breakpoint_add_requested(address);
    }
}

void debugger_panel::start_run_to_main() {
    run_to_main_ = false;
    const auto named = opentm::tm_core::functions_named(symbols_, "main");
    if (named.empty() || named[0]->name != "main") {
        emit log_message(tr("-- there is no symbol for main(), so the program stays at its first instruction"));
        return;
    }
    if (named[0]->address == pc_) return;
    main_breakpoint_ = named[0]->address;
    main_started_    = false;
    emit log_message(tr("-- running to main() at %1").arg(hex64(main_breakpoint_)));
    emit breakpoint_add_requested(main_breakpoint_);   // on_breakpoint_added goes on
}

void debugger_panel::end_run_to_main() {
    if (main_breakpoint_ == 0) return;
    emit breakpoint_clear_requested(std::exchange(main_breakpoint_, 0));
}

void debugger_panel::show_code_at(quint64 address, quint64 source_address) {
    show_source_at(source_address != 0 ? source_address : address);
    focus_address_ = address;
    const quint64 chunk = 0x100;
    const auto base = (address >= chunk) ? ((address - chunk) & ~(chunk - 1)) : 0;
    request_disassembly(base);
}

void debugger_panel::on_memory_ready(quint64 address, QByteArray bytes) {
    if (stepper_ && step_read_ == address && step_read_ != 0) {
        step_read_ = 0;
        bool ok = false;
        const auto value = bytes.left(8).toHex().toULongLong(&ok, 16);
        do_step(stepper_->on_memory(ok && bytes.size() >= 8 ? std::optional<std::uint64_t>(value) : std::nullopt));
        return;
    }
    if (stack_requests_.remove(address)) {
        show_callstack(address, bytes);
        return;
    }
    if (memory_requests_.remove(address)) {
        show_memory(address, bytes);
        return;
    }

    code_base_ = address;
    code_      = std::move(bytes);

    const std::span<const std::byte> view(
        reinterpret_cast<const std::byte*>(code_.constData()),
        static_cast<std::size_t>(code_.size()));
    insns_ = disasm_.disassemble(view, code_base_);
    redraw_disassembly();
}

QString debugger_panel::source_for(quint64 address, bool full_path) const {
    const auto at = lines_.find(address);
    if (!at) return {};
    auto file = QString::fromStdString(at->file);
    if (!full_path) {
        const auto cut = std::max(file.lastIndexOf(QLatin1Char('/')), file.lastIndexOf(QChar(0x5c)));   // backslash
        if (cut >= 0) file = file.mid(cut + 1);
    }
    return QStringLiteral("%1:%2").arg(file).arg(at->line);
}

QString debugger_panel::symbol_for(quint64 address) const {
    const auto named = symbols_.describe(address);
    return named ? QString::fromStdString(*named) : QString();
}

void debugger_panel::clear_symbols() {
    symbols_ = {};
    lines_   = {};
    sources_.clear();
    end_step();
    program_code_.clear();
    source_->clear();
    refresh_breakpoints();
    redraw_disassembly();
    refresh_actions();
}

bool debugger_panel::load_symbols(const QString& path, QString* error) {
    std::string err;
    if (!symbols_.load(path.toStdString(), &err)) {
        if (error) *error = QString::fromStdString(err);
        emit log_message(tr("!! symbols: %1").arg(QString::fromStdString(err)));
        return false;
    }
    emit log_message(tr("-- %1 function symbols from %2").arg(symbols_.size()).arg(path));

    std::string line_err;
    if (lines_.load(path.toStdString(), &line_err)) {
        emit log_message(tr("-- %1 source line rows").arg(lines_.size()));
    } else {
        emit log_message(tr("-- no source lines: %1").arg(QString::fromStdString(line_err)));
    }
    end_step();
    sources_.build(lines_, symbols_);
    program_code_.load(path.toStdString());
    QStringList files;
    for (const auto& f : sources_.files()) files << QString::fromStdString(f);
    source_->set_program(path, files);
    if (have_regs_ && lines_.find(pc_)) {
        show_source_at(pc_);
    } else if (const auto main = opentm::tm_core::functions_named(symbols_, "main"); !main.empty()) {
        show_source_at(main[0]->address);
    }

    refresh_breakpoints();
    redraw_disassembly();
    refresh_actions();
    return true;
}

void debugger_panel::request_callstack() {
    stack_view_->clear();
    if (!have_regs_) return;

    for (int i = 0; i < threads_view_->topLevelItemCount(); ++i) {
        auto* item = threads_view_->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toULongLong() == thread_id_) {
            stack_top_ = item->data(4, Qt::UserRole).toULongLong();
            break;
        }
    }

    //r1 = sp
    const auto sp = regs_.gpr[1];
    if (sp == 0) return;

    auto window = stack_window;
    if (stack_top_ > sp && (stack_top_ - sp) < window) {
        window = static_cast<quint32>(stack_top_ - sp);
    }
    if (window < 32) return;

    stack_requests_.insert(sp);
    emit memory_requested(sp, window);
}

void debugger_panel::show_callstack(quint64 base, const QByteArray& stack) {
    const std::span<const std::byte> view(
        reinterpret_cast<const std::byte*>(stack.constData()),
        static_cast<std::size_t>(stack.size()));
    auto frames = opentm::tm_core::walk_stack(view, base, pc_, base);
    namespace dbgp = opentm::tm_core::dbgp;
    if (const auto* f = symbols_.find(pc_); f && f->size != 0 && regs_.has_spr(dbgp::spr_lr)) {
        if (const auto layout = opentm::tm_core::frame_at(program_code_, *f, pc_)) {
            frames = opentm::tm_core::walk_stack(view, base, pc_, base, layout->size, layout->lr_in_register ? std::optional(regs_.lr) : std::nullopt);
        }
    }

    stack_view_->clear();
    int level = 0;
    for (const auto& f : frames) {
        auto* item = new QTreeWidgetItem(stack_view_);
        item->setData(1, Qt::UserRole, QVariant::fromValue<qulonglong>(f.address));
        item->setText(0, QString::number(level++));
        item->setText(1, hex64(f.address));
        item->setText(2, symbol_for(f.address));
        // a caller goes on after its call, which can be the next line already
        const auto in_line = level > 1 ? f.address - 4 : f.address;
        item->setData(3, Qt::UserRole, QVariant::fromValue<qulonglong>(in_line));
        item->setText(3, source_for(in_line));
        item->setToolTip(3, source_for(in_line, true));
        item->setText(4, hex64(f.frame));
    }
    for (int c = 0; c < stack_view_->columnCount(); ++c) stack_view_->resizeColumnToContents(c);
}

void debugger_panel::stack_frame_activated() {
    const auto* item = stack_view_->currentItem();
    if (!item) return;
    bool ok = false;
    const auto address = item->data(1, Qt::UserRole).toULongLong(&ok);
    if (ok && address != 0) show_code_at(address, item->data(3, Qt::UserRole).toULongLong());
}

void debugger_panel::go_to_memory() {
    auto text = memory_edit_->text().trimmed();
    if (text.isEmpty()) return;
    if (text.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) text = text.mid(2);
    bool ok = false;
    const auto address = text.toULongLong(&ok, 16);
    if (!ok) {
        emit log_message(tr("!! debugger: '%1' is not a hex address").arg(memory_edit_->text()));
        return;
    }
    memory_requests_.insert(address);
    emit memory_requested(address, memory_window);
}

void debugger_panel::show_memory(quint64 address, const QByteArray& data) {
    memory_view_->clear();
    constexpr int per_row = 16;
    for (int offset = 0; offset < data.size(); offset += per_row) {
        const auto row = data.mid(offset, per_row);
        QString hex, ascii;
        for (int i = 0; i < row.size(); ++i) {
            const auto b = static_cast<unsigned char>(row.at(i));
            hex += QStringLiteral("%1 ").arg(b, 2, 16, QChar('0'));
            ascii += (b >= 0x20 && b < 0x7f) ? QChar(b) : QChar('.');
        }
        auto* item = new QTreeWidgetItem(memory_view_);
        item->setText(0, hex64(address + static_cast<quint64>(offset)));
        item->setText(1, hex.trimmed());
        item->setText(2, ascii);
    }
    for (int c = 0; c < memory_view_->columnCount(); ++c) memory_view_->resizeColumnToContents(c);
}

void debugger_panel::on_memory_read_failed(quint64 address, quint32 status) {
    if (stepper_ && step_read_ == address && step_read_ != 0) {
        step_read_ = 0;
        do_step(stepper_->on_memory(std::nullopt));
        return;
    }
    if (memory_requests_.remove(address)) {
        emit log_message(tr("!! debugger: cannot read %1 - not mapped?").arg(hex64(address)));
        return;
    }
    if (stack_requests_.remove(address)) {
        emit log_message(tr("!! debugger: could not read the stack at %1, so there is no callstack to show").arg(hex64(address)));
        return;
    }
    last_read_status_ = status;
    emit log_message(tr("!! debugger: cannot read %1 (status 0x%2) - is that address mapped in this process?").arg(hex64(address)).arg(status, 8, 16, QChar('0')));
}

void debugger_panel::redraw_disassembly() {
    for (const auto& insn : insns_) {
        if (insn.address == pc_) { pc_insn_ = insn; break; }
    }
    code_view_->clear();
    QTreeWidgetItem* pc_item    = nullptr;
    QTreeWidgetItem* focus_item = nullptr;
    QString last_source;
    const auto tint    = palette().color(QPalette::Highlight);
    const auto on_tint = palette().color(QPalette::HighlightedText);

    for (const auto& insn : insns_) {
        auto* item = new QTreeWidgetItem(code_view_);
        item->setData(col_address, Qt::UserRole, QVariant::fromValue<qulonglong>(insn.address));
        item->setText(col_address, hex64(insn.address));
        item->setText(col_opcode, QStringLiteral("%1").arg(insn.opcode, 8, 16, QChar('0')));
        item->setText(col_text, QString::fromStdString(insn.text()));
        if (const auto* sym = symbols_.find(insn.address);
            sym != nullptr && sym->address == insn.address) {
            item->setText(col_symbol, QString::fromStdString(sym->name));
        }
        const auto here = source_for(insn.address);
        if (!here.isEmpty() && here != last_source) {
            item->setText(col_source, here);
            last_source = here;
        }

        const bool at_pc = have_regs_ && insn.address == pc_;
        QString marker;
        if (breakpoints_.contains(insn.address)) marker += QStringLiteral("*");
        if (at_pc)                               marker += QStringLiteral(">");
        item->setText(col_marker, marker);

        if (at_pc) {
            for (int c = 0; c < code_view_->columnCount(); ++c) {
                item->setBackground(c, tint);
                item->setForeground(c, on_tint);
            }
            pc_item = item;
        }
        if (focus_address_ != 0 && insn.address == focus_address_) focus_item = item;
    }

    if (auto* land = focus_item ? focus_item : pc_item) {
        code_view_->setCurrentItem(land);
        code_view_->scrollToItem(land, QAbstractItemView::PositionAtCenter);
    }
    focus_address_ = 0;
    refresh_actions();
}

void debugger_panel::toggle_breakpoint_here() {
    const auto address = selected_address();
    if (address == 0) return;
    if (breakpoints_.contains(address)) {
        emit breakpoint_clear_requested(address);
    } else {
        emit breakpoint_add_requested(address);
    }
}

void debugger_panel::on_breakpoint_added(quint64 address, quint32 status) {
    if (address == main_breakpoint_ && address != 0 && !main_started_) {
        if (status == 0 || status == 0xffffffffu) {
            main_started_ = true;
            breakpoints_.insert(address);
            refresh_breakpoints();
            do_resume();
            return;
        }
        main_breakpoint_ = 0;
    }
    if (status == 0xffffffffu) {
        breakpoints_.insert(address);
        emit log_message(tr("-- a breakpoint was already set at %1 (left from an earlier session); it is listed now, press again to remove it").arg(hex64(address)));
        refresh_breakpoints();
        redraw_disassembly();
        return;
    }
    if (status != 0) {
        emit log_message(tr("    !! debugger: breakpoint at %1 refused (0x%2)").arg(hex64(address)).arg(status, 8, 16, QChar('0')));
        return;
    }
    breakpoints_.insert(address);
    refresh_breakpoints();
    redraw_disassembly();
}

void debugger_panel::on_breakpoint_removed(quint64 address, quint32 status) {
    if (status != 0) return;
    breakpoints_.remove(address);
    refresh_breakpoints();
    redraw_disassembly();
}

std::optional<quint64> debugger_panel::step_destination(quint64 pc, bool over) const {
    // find the instruction we are sitting on
    const opentm::tm_core::ppc_insn* here = nullptr;
    for (const auto& i : insns_) {
        if (i.address == pc) { here = &i; break; }
    }
    if (here == nullptr && pc_insn_ && pc_insn_->address == pc) here = &*pc_insn_;
    if (here == nullptr || !here->valid) return std::nullopt;

    if (!here->is_branch) return pc + 4;
    // stepping over a call means landing where it returns to
    if (over && here->is_call) return pc + 4;

    if (here->branch_target) return *here->branch_target;

    using indirect = opentm::tm_core::ppc_insn::indirect;
    if (!have_regs_) return std::nullopt;
    namespace dbgp = opentm::tm_core::dbgp;
    if (here->through == indirect::via_lr && regs_.has_spr(dbgp::spr_lr))   return regs_.lr;
    if (here->through == indirect::via_ctr && regs_.has_spr(dbgp::spr_ctr)) return regs_.ctr;
    return std::nullopt;
}

bool debugger_panel::by_line() const {
    return step_by_->currentIndex() == 0 && have_regs_ && !program_code_.empty() && lines_.find(pc_);
}

opentm::tm_core::step_registers debugger_panel::step_registers_now() const {
    return {regs_.pc, regs_.gpr[1], regs_.lr, regs_.ctr};
}

void debugger_panel::step_line(opentm::tm_core::line_stepper::mode mode) {
    namespace dbgp = opentm::tm_core::dbgp;
    if (stepper_ && running_) return;   // the key again before the last step is done
    if (!have_regs_ || pc_ == 0) {
        emit log_message(tr("-- nothing is stopped, so there is nowhere to step from"));
        return;
    }
    if (!regs_.has_spr(dbgp::spr_lr) || !regs_.has_spr(dbgp::spr_ctr) || !regs_.has_gpr(1)) {
        emit log_message(tr("-- the thread waits in a system call, so it cannot be stepped. Set a breakpoint and use Resume."));
        return;
    }
    end_step();
    // a file that is not on this PC would only say so
    stepper_.emplace(program_code_, symbols_, lines_, [this](std::uint64_t address) {
        const auto at = lines_.find(address);
        return at && source_->has(QString::fromStdString(at->file));
    });
    step_thread_ = thread_id_;
    step_from_   = 0;
    do_step(stepper_->start(mode, step_registers_now()));
}

void debugger_panel::do_step(const opentm::tm_core::line_stepper::action& next) {
    using kind = opentm::tm_core::line_stepper::action::kind;
    switch (next.what) {
    case kind::run: {
        step_wants_registers_ = false;
        ++step_runs_;
        QList<quint64> stops;
        for (auto address : next.stops) stops.append(address);
        emit step_requested(step_thread_, stops, process_threads());
        running_ = true;
        stopped_ = false;
        status_->setText(tr("stepping..."));
        // most steps are over before anybody could read that
        QTimer::singleShot(300, this, [this] { if (stepper_) refresh_actions(); });
        break;
    }
    case kind::read:
        step_read_ = next.address;
        emit memory_requested(next.address, 8);
        break;
    case kind::failed:
        emit log_message(tr("!! step: %1").arg(QString::fromStdString(next.why)));
        [[fallthrough]];
    case kind::done: {
        const auto thread = step_thread_;
        const bool moved  = running_;
        end_step();
        if (moved) on_thread_stopped(thread, regs_.pc, opentm::tm_core::dbgp::stop_reason_breakpoint);
        break;
    }
    }
}

void debugger_panel::end_step() {
    stepper_.reset();
    step_read_ = 0;
    step_wants_registers_ = false;
}

void debugger_panel::step_out() { step_line(opentm::tm_core::line_stepper::mode::out); }

void debugger_panel::step_into() {
    if (by_line()) {
        step_line(opentm::tm_core::line_stepper::mode::into);
        return;
    }
    if (!have_regs_ || pc_ == 0) {
        emit log_message(tr("-- nothing is stopped, so there is nowhere to step from"));
        return;
    }
    const auto dest = step_destination(pc_, false);
    if (!dest) {
        emit log_message(tr("    !! debugger: cannot work out where %1 goes").arg(hex64(pc_)));
        return;
    }

    QList<quint64> targets{*dest};
    // a conditional branch may fall through instead, so cover both...
    for (const auto& i : insns_) {
        if (i.address == pc_ && i.is_conditional && *dest != pc_ + 4) {
            targets.append(pc_ + 4);
            break;
        }
    }
    emit log_message(tr("-- step into from %1").arg(hex64(pc_)));
    step_from_ = pc_;
    emit step_requested(thread_id_, targets, {});
    status_->setText(tr("stepping from %1...").arg(hex64(pc_)));
}

void debugger_panel::step_over() {
    if (by_line()) {
        step_line(opentm::tm_core::line_stepper::mode::over);
        return;
    }
    if (!have_regs_ || pc_ == 0) {
        emit log_message(tr("-- nothing is stopped, so there is nowhere to step from"));
        return;
    }
    const auto dest = step_destination(pc_, true);
    if (!dest) {
        emit log_message(tr("    !! debugger: cannot work out where %1 goes").arg(hex64(pc_)));
        return;
    }
    emit log_message(tr("-- step over from %1 to %2").arg(hex64(pc_), hex64(*dest)));
    step_from_ = pc_;
    emit step_requested(thread_id_, QList<quint64>{*dest}, {});
    status_->setText(tr("stepping from %1...").arg(hex64(pc_)));
}

QList<quint64> debugger_panel::process_threads() const {
    if (!all_threads_.isEmpty()) return all_threads_;
    if (thread_id_ != 0) return {thread_id_};
    return {};
}

void debugger_panel::do_resume() {
    const auto ids = process_threads();
    if (ids.isEmpty()) return;
    end_step();
    emit resume_requested(ids);
}

void debugger_panel::do_halt() {
    const auto ids = process_threads();
    if (ids.isEmpty()) return;
    emit halt_requested(ids);
}

void debugger_panel::on_thread_stopped(quint64 thread_id, quint64 address, quint32 reason) {
    if (stepper_ && thread_id == step_thread_ && reason == opentm::tm_core::dbgp::stop_reason_breakpoint && !breakpoints_.contains(address) && stepper_->expects(address)) {
        step_wants_registers_ = true;   // on_registers_ready goes on
        emit registers_requested(thread_id);
        return;
    }
    end_step();
    auto_halted_ = true;   // it stands, so there is no need to stop it for attaching
    if (step_from_ != 0 && address == step_from_ && reason == opentm::tm_core::dbgp::stop_reason_breakpoint && !breakpoints_.contains(address)) {
        step_from_ = 0;
        emit log_message(tr("!! a breakpoint at %1 that is not in the list, probably from an earlier session, stops the thread as soon as it starts. Removing it, so step again.").arg(hex64(address)));
        emit breakpoint_clear_requested(address);
    } else {
        step_from_ = 0;
    }

    thread_id_ = thread_id;
    pc_        = address;
    stopped_   = true;
    running_   = false;

    emit log_message(tr("    ** debugger: thread %1 stopped at %2: %3").arg(hex_short(thread_id), hex64(address), QString::fromLatin1(opentm::tm_core::dbgp::stop_reason_name(reason))));

    end_run_to_main();
    emit registers_requested(thread_id);
    show_code_at(address);
    refresh_source();
    refresh_actions();
    emit thread_list_refresh_requested();   // there may be new ones, which have to run on as well
}

void debugger_panel::on_halt_finished(quint32 status) {
    if (status != 0) {
        emit log_message(tr("!! debugger: halt refused (status 0x%1)").arg(status, 8, 16, QChar('0')));
        return;
    }
    end_step();
    on_running_changed(false);
    end_run_to_main();
    emit log_message(tr("-- halted; re-reading thread states"));
    halt_settle_retries_ = 5;
    emit thread_list_refresh_requested();
}

void debugger_panel::on_running_changed(bool running) {
    if (stepper_) {
        // short stops in between are no news
        running_ = true;
        stopped_ = false;
        if (!running) {
            // unless no stop follows, as when the console refuses to continue
            QTimer::singleShot(1000, this, [this, run = step_runs_] {
                if (!stepper_ || run != step_runs_ || step_wants_registers_ || step_read_ != 0) return;
                emit log_message(tr("!! step: the program did not go on"));
                end_step();
                on_running_changed(false);
            });
        }
        return;
    }
    running_ = running;
    if (running) stopped_ = false;
    refresh_source();
    refresh_actions();
}

void debugger_panel::on_registers_ready(quint64 thread_id, opentm::tm_core::dbgp::ppu_registers regs) {
    thread_id_ = thread_id;
    regs_      = regs;
    have_regs_ = true;
    if (stepper_ && step_wants_registers_ && thread_id == step_thread_) {
        step_wants_registers_ = false;
        do_step(stepper_->on_stop(step_registers_now()));
        return;
    }
    show_registers(regs);

    if (!regs.has_spr(opentm::tm_core::dbgp::spr_pc)) {
        emit log_message(tr("!! debugger: thread %1 came without a pc. It is probably not halted - Resume still works.").arg(hex_short(thread_id)));
        have_regs_ = false;
        refresh_actions();
        return;
    }

    request_callstack();

    if (regs.pc != 0) {
        const bool moved = (regs.pc != pc_);
        pc_ = regs.pc;
        address_edit_->setText(hex64(pc_));
        refresh_source();
        if (run_to_main_ && !running_ && !all_threads_.isEmpty()) start_run_to_main();
        // fetch the code around the PC unless we are already looking at it
        const bool have_it = !insns_.empty() && pc_ >= insns_.front().address && pc_ <= insns_.back().address;
        if (moved || !have_it) {
            show_code_at(pc_);
            return;
        }
    }
    redraw_disassembly();
}

void debugger_panel::show_registers(const opentm::tm_core::dbgp::ppu_registers& regs) {
    const int rows = static_cast<int>(opentm::tm_core::dbgp::ppu_gpr_count) + 7;
    regs_view_->setRowCount(rows);

    auto put = [this](int row, const QString& name, quint64 value, int width) {
        auto* n = new QTableWidgetItem(name);
        auto* v = new QTableWidgetItem(QStringLiteral("%1").arg(value, width, 16, QChar('0')));
        regs_view_->setItem(row, 0, n);
        regs_view_->setItem(row, 1, v);
    };

    // the console leaves these out while the thread waits in a system call
    auto missing = [this](int row, const QString& name) {
        auto* v = new QTableWidgetItem(tr("not available"));
        v->setToolTip(tr("The console does not deliver this register while the thread waits in a system call"));
        regs_view_->setItem(row, 0, new QTableWidgetItem(name));
        regs_view_->setItem(row, 1, v);
    };
    namespace dbgp = opentm::tm_core::dbgp;
    auto put_spr = [&](int row, const QString& name, quint64 value, int width, std::uint16_t bit) {
        if (regs.has_spr(bit)) put(row, name, value, width);
        else                   missing(row, name);
    };

    int row = 0;
    put(row, QStringLiteral("pc"),  regs.pc,  16); ++row;
    put_spr(row, QStringLiteral("lr"),  regs.lr,  16, dbgp::spr_lr);  ++row;
    put_spr(row, QStringLiteral("ctr"), regs.ctr, 16, dbgp::spr_ctr); ++row;
    put(row, QStringLiteral("cr"),  regs.cr,   8);
    if (auto* item = regs_view_->item(row, 1)) item->setToolTip(decode_cr(regs.cr));
    ++row;
    {
        auto* n = new QTableWidgetItem(QStringLiteral("cr0-7"));
        auto* v = new QTableWidgetItem(decode_cr(regs.cr));
        regs_view_->setItem(row, 0, n);
        regs_view_->setItem(row, 1, v);
        ++row;
    }
    put_spr(row, QStringLiteral("xer"),   regs.xer,  16, dbgp::spr_xer);  ++row;
    put_spr(row, QStringLiteral("fpscr"), regs.fpscr, 8, dbgp::spr_fpscr); ++row;
    for (std::size_t i = 0; i < opentm::tm_core::dbgp::ppu_gpr_count; ++i, ++row) {
        const auto name = QStringLiteral("r%1").arg(i);
        if (regs.has_gpr(i)) put(row, name, regs.gpr[i], 16);
        else                 missing(row, name);
    }
    regs_view_->resizeColumnToContents(0);
}

void debugger_panel::edit_register(int row, int) {
    const int first_gpr = 7;
    if (row < first_gpr || !have_regs_) return;
    const auto index = static_cast<unsigned>(row - first_gpr);
    if (!regs_.has_gpr(index)) return;

    bool ok = false;
    const auto current = QStringLiteral("%1").arg(regs_.gpr[index], 16, 16, QChar('0'));
    const auto text = QInputDialog::getText(this, tr("Set r%1").arg(index), tr("New value (hex):"), QLineEdit::Normal, current, &ok);
    if (!ok) return;
    auto trimmed = text.trimmed();
    if (trimmed.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) trimmed = trimmed.mid(2);
    bool parsed = false;
    const auto value = trimmed.toULongLong(&parsed, 16);
    if (!parsed) {
        emit log_message(tr("    !! debugger: '%1' is not a hex value").arg(text));
        return;
    }
    emit gpr_write_requested(thread_id_, index, value);
    emit registers_requested(thread_id_);
}

void debugger_panel::on_threads_ready(std::uint32_t, QList<opentm::tm_core::dbgp::ppu_thread_info> threads) {
    threads_view_->clear();
    all_threads_.clear();
    QTreeWidgetItem* halted = nullptr;
    for (const auto& t : threads) {
        all_threads_.append(t.thread_id);
        auto* item = new QTreeWidgetItem(threads_view_);
        item->setData(0, Qt::UserRole, QVariant::fromValue<qulonglong>(t.thread_id));
        item->setData(1, Qt::UserRole, t.state);
        item->setText(0, hex_short(t.thread_id));
        item->setText(1, QString::fromLatin1(opentm::tm_core::dbgp::ppu_thread_state_name(t.state)));
        item->setText(2, QString::fromStdString(t.name));
        item->setText(3, QString::number(t.priority));
        item->setText(4, tr("%1  (%2 KB)").arg(hex64(t.stack_addr)).arg(t.stack_size / 1024));
        if (!halted && t.state == thread_state_stop) halted = item;
    }
    if (!halted && !auto_halted_ && !all_threads_.isEmpty()) {
        auto_halted_ = true;
        emit log_message(tr("-- stopping the process to attach"));
        emit halt_requested(all_threads_);
        refresh_actions();
        return;
    }

    if (!halted && halt_settle_retries_ > 0) {
        --halt_settle_retries_;
        QTimer::singleShot(200, this, [this] { emit thread_list_refresh_requested(); });
        refresh_actions();
        return;
    }
    if (halted) halt_settle_retries_ = 0;

    if (halted && thread_id_ == 0) {
        threads_view_->setCurrentItem(halted);
    } else if (thread_id_ != 0) {
        for (int i = 0; i < threads_view_->topLevelItemCount(); ++i) {
            auto* item = threads_view_->topLevelItem(i);
            if (item->data(0, Qt::UserRole).toULongLong() != thread_id_) continue;
            threads_view_->setCurrentItem(item);
            stack_top_ = item->data(4, Qt::UserRole).toULongLong();
            if (item->data(1, Qt::UserRole).toUInt() == thread_state_stop && !have_regs_) {
                emit registers_requested(thread_id_);
            }
            break;
        }
    }
    refresh_actions();
}

void debugger_panel::on_modules_ready(std::uint32_t, QList<opentm::tm_core::dbgp::prx_info> modules) {
    modules_view_->clear();
    for (const auto& m : modules) {
        auto* item = new QTreeWidgetItem(modules_view_);
        item->setText(0, QString::fromStdString(m.name));
        item->setText(1, hex_short(m.attribute));
        item->setText(2, hex_short(m.start_entry));
        item->setText(3, hex_short(m.stop_entry));
        item->setText(4, QString::number(m.mem_size));
        item->setToolTip(0, QString::fromStdString(m.path));
    }
    for (int c = 0; c < modules_view_->columnCount(); ++c) modules_view_->resizeColumnToContents(c);
}

void debugger_panel::on_process_ready(quint32 pid, opentm::tm_core::dbgp::process_info info) {
    process_view_->clear();
    auto row = [this](const QString& name, const QString& value) {
        auto* item = new QTreeWidgetItem(process_view_);
        item->setText(0, name);
        item->setText(1, value);
    };
    row(tr("Process"),      hex_short(pid));
    row(tr("Path"),         QString::fromStdString(info.self_path));
    row(tr("Parent"),       info.parent_pid == 0 ? tr("no parent") : hex_short(info.parent_pid));
    row(tr("PPU threads"),  QString::number(info.ppu_thread_count));
    row(tr("SPU threads"),  QString::number(info.spu_thread_count));
    row(tr("Raw SPU"),      QString::number(info.raw_spu_count));
    row(tr("Max phys mem"), hex64(info.max_physical_mem_size));
    row(tr("Debug flags"),  hex_short(info.debug_flags));
    process_view_->resizeColumnToContents(0);

    emit modules_requested(pid);
}

void debugger_panel::thread_selected() {
    const auto* item = threads_view_->currentItem();
    if (!item) return;
    bool ok = false;
    const auto tid = item->data(0, Qt::UserRole).toULongLong(&ok);
    if (!ok || tid == 0) return;
    thread_id_ = tid;
    stack_top_ = item->data(4, Qt::UserRole).toULongLong();

    const auto state = item->data(1, Qt::UserRole).toUInt();
    if (state != thread_state_stop) {
        have_regs_ = false;
        regs_view_->setRowCount(0);
        if (tid != reported_thread_ || state != reported_state_) {
            reported_thread_ = tid;
            reported_state_  = state;
            emit log_message(tr("-- thread %1 is %2, not halted. Press Halt to read its registers.").arg(hex_short(tid), QString::fromLatin1(opentm::tm_core::dbgp::ppu_thread_state_name(state))));
        }
        refresh_actions();
        return;
    }
    reported_thread_ = tid;
    reported_state_  = state;
    emit registers_requested(tid);
}

void debugger_panel::release_process() {
    if (!supported_) return;

    end_step();
    run_to_main_     = false;
    main_breakpoint_ = 0;
    const auto all = std::exchange(breakpoints_, {});   // the answer can come back at once
    for (auto address : all) emit breakpoint_clear_requested(address);
    if (watch_mode_ != 0) emit watchpoint_clear_requested();
    watch_mode_ = 0;

    const auto ids = process_threads();
    if (!ids.isEmpty()) {
        emit log_message(tr("-- letting the process run again before detaching"));
        emit resume_requested(ids);
    }
}

void debugger_panel::on_process_changed(quint32 pid) {
    // a reload replaces every thread id and invalidates the code we cached
    emit log_message(tr("-- now looking at process 0x%1").arg(pid, 0, 16));
    on_session_invalidated();
}

void debugger_panel::on_session_invalidated() {
    auto_halted_ = false;
    halt_settle_retries_ = 0;
    pc_insn_.reset();
    stack_requests_.clear();
    memory_requests_.clear();
    if (stack_view_) stack_view_->clear();
    if (memory_view_) memory_view_->clear();
    all_threads_.clear();
    reported_thread_ = 0;
    reported_state_  = 0xffffffffu;
    breakpoints_.clear();
    watch_mode_ = 0;
    main_breakpoint_ = 0;
    end_step();
    have_regs_ = false;
    stopped_   = false;
    refresh_breakpoints();
    insns_.clear();
    code_.clear();
    running_   = false;
    pc_        = 0;
    thread_id_ = 0;
    code_view_->clear();
    regs_view_->setRowCount(0);
    threads_view_->clear();
    refresh_actions();
}

} // namespace opentm::tm_ui
