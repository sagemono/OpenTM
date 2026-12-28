#pragma once

#include <tm_session/load_options.h>
#include <tm_session/session_api.h>
#include <tm_session/session_factory.h>
#include <tm_session/target_record.h>

#include <QHash>
#include <QMainWindow>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class QDockWidget;
class QPlainTextEdit;
class QToolBar;
class QToolButton;

namespace opentm::tm_ui {

class debugger_panel;

class debugger_window : public QMainWindow {
    Q_OBJECT
public:
    explicit debugger_window(const session_backend& backend, const target_record& target, QWidget* parent = nullptr);
    ~debugger_window() override;

    void attach();
    // let the process run on and give the console free
    void detach();
    void load_program();
    void reset_console();
    // resume the process rather than leaving it stopped behind 
    void closeEvent(QCloseEvent* e) override;
    // ask the session server which consoles it already has open
    void discover_targets();

private:
    struct program_to_load {
        QString      path;
        QString      serve_dir;   // empty = leave as it is
        bool         on_console = false;
        bool         run_to_main = false;
        load_options options;
    };
    enum class detach_step { none, asking, releasing, disconnecting };

    void build_ui();
    void build_panes();
    void save_layout();
    void restore_layout();
    void reset_layout();
    static QStringList pane_order();
    std::optional<target_record> selected_target() const;   // nullopt if the address makes no sense
    void select_type(opentm::tm_core::target_type type);
    void follow_target_choice(int row);
    void wire_session();
    void drop_session();
    void refresh_buttons();
    void begin_detach(bool disconnect_console);
    void finish_release();
    void finish_detach();
    void start_load(const program_to_load& program);
    void expect_restart(const QString& program);
    void build_reset_button(QToolBar* bar);
    QString reset_choice_text() const;
    void load_symbols_beside(const QString& host_path);
    void ask_for_process_list();
    void try_symbols_for(const QString& kit_path);
    void append_log(const QString& line);
    void set_state(const QString& text);

    session_backend  backend_;
    target_record    target_;
    session_api*     session_ = nullptr;
    bool             ready_        = false;
    bool             asked_for_processes_ = false;
    std::uint32_t    pid_          = 0;
    detach_step      detach_       = detach_step::none;
    bool             detach_disconnects_ = true;
    std::optional<program_to_load> pending_load_;   // until the running process has ended
    bool             restarting_   = false;         // we have reset the console and it is not back yet
    int              restarts_     = 0;
    QString          restarting_for_;               // the program that is loaded then, if any
    QString          self_path_;
    bool             warned_stale_ = false;

    debugger_panel*  panel_    = nullptr;
    QLabel*          state_    = nullptr;
    QLabel*          server_warning_ = nullptr;
    QComboBox*       target_box_  = nullptr;
    QComboBox*       type_box_    = nullptr;
    QToolButton*     attach_btn_  = nullptr;
    QToolButton*     detach_btn_  = nullptr;
    QToolButton*     load_btn_    = nullptr;
    QToolButton*     reset_btn_   = nullptr;
    int              reset_kind_  = target_record::reset_full_soft;
    int              reset_mode_  = target_record::reset_debug_mode;
    QHash<QString, QDockWidget*> docks_;
};

} // namespace opentm::tm_ui
