#pragma once

#include <tm_core/dbgp_codec.h>
#include <tm_core/deci3_codec.h>
#include <tm_core/ppc_disasm.h>

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QSet>
#include <QString>

#include <cstdint>
#include <optional>

namespace opentm::tm_core { class tcp_connection; }

namespace opentm::tm_ui {

class session_controller;

class debug_controller : public QObject {
    Q_OBJECT
public:
    explicit debug_controller(opentm::tm_core::tcp_connection* conn, session_controller* session, QObject* parent = nullptr);
    ~debug_controller() override;

    static constexpr std::uint32_t memory_chunk = 0x100;
    static constexpr std::uint32_t max_read     = 0x100000;   // for one read_memory, every chunk is a request

    // an arbitrary window becomes this many aligned reads
    static constexpr quint64 chunk_base(quint64 address) noexcept {
        return address & ~static_cast<quint64>(memory_chunk - 1);
    }
    static constexpr int chunk_count(quint64 address, quint32 length) noexcept {
        if (length == 0) return 0;
        return static_cast<int>((chunk_base(address + length - 1) - chunk_base(address)) / memory_chunk) + 1;
    }

    std::uint32_t process_id() const noexcept { return pid_; }
    bool is_running() const noexcept { return running_; }
    QList<quint64> breakpoints() const;
    bool has_breakpoint(std::uint64_t address) const;
    std::uint64_t watch_address() const noexcept { return watch_address_; }
    std::uint32_t watch_mode() const noexcept { return watch_mode_; }   // 0 = no watchpoint

public slots:
    void set_process(std::uint32_t pid);

    void attach_process();
    void refresh_thread_list();
    void forget_state();
    // the same, but the console may keep the breakpoints: they are removed when this process is attached again
    void connection_lost();

    void read_memory(quint64 address, quint32 length);
    void write_memory(quint64 address, QByteArray data);

    void read_registers(quint64 thread_id);
    void write_gpr(quint64 thread_id, unsigned index, quint64 value);

    void set_breakpoint(quint64 address);
    void clear_breakpoint(quint64 address);

    // there is one watchpoint and it covers the 8 aligned bytes around the address
    void set_watchpoint(quint64 address, quint32 mode);
    void clear_watchpoint();

    void resume(QList<quint64> thread_ids);
    void halt(QList<quint64> thread_ids);
    //steps are temp breakpoints
    void step_to(quint64 thread_id, quint64 address);
    //a conditional branch needs covering at both the target and the fallthru, since which one is taken is not known until it runs
    // others: threads that run meanwhile, as what is stepped over may wait for them
    void step_to_any(quint64 thread_id, QList<quint64> addresses, QList<quint64> others = {});

    void on_frame_received(opentm::tm_core::deci3_frame f);

signals:
    void log_message(QString line);
    void memory_ready(quint64 address, QByteArray data);
    void memory_read_failed(quint64 address, quint32 status);
    void memory_written(quint64 address, quint32 status);
    void registers_ready(quint64 thread_id, opentm::tm_core::dbgp::ppu_registers regs);
    void registers_written(quint64 thread_id, quint32 status);
    void breakpoint_added(quint64 address, quint32 status);
    void breakpoint_removed(quint64 address, quint32 status);
    void watchpoint_changed(quint64 address, quint32 mode, quint32 status);   // mode 0 = removed
    void thread_stopped(quint64 thread_id, quint64 address, quint32 reason);
    void running_changed(bool running);
    void halt_finished(quint32 status);
    void process_changed(quint32 pid);
    void process_list_stale();   // some process was created or has ended

private:
    enum class kind {
        read_memory,
        write_memory,
        read_registers,
        write_registers,
        set_breakpoint,
        clear_breakpoint,
        clear_step_breakpoint,
        clear_leftover,
        leftover_instruction,
        set_watchpoint,
        clear_watchpoint,
        toggle_watchpoint,
        toggle_breakpoint,
        original_instruction,
        pass_instruction,
        pass_registers,
        attach,
        thread_list,
        spu_resume,
        resume,
        halt,
        step,
    };

    struct pending {
        kind          what = kind::read_memory;
        std::uint64_t address   = 0;
        std::uint64_t thread_id = 0;
        std::uint32_t group     = 0;
    };

    // one ui level read fanned out over however many aligned chunks it covers...
    struct read_group {
        std::uint64_t address = 0;
        std::uint32_t length  = 0;
        int           outstanding = 0;
        std::uint32_t last_status = 0;
        QHash<quint64, QByteArray> chunks;
    };

    std::uint32_t send_dbgp(std::uint32_t cmd, const std::vector<std::byte>& body, const pending& p);
    void set_running(bool on);
    void on_memory_chunk(const opentm::tm_core::dbgp::response& r, const pending& p);
    void on_stop_event(const opentm::tm_core::dbgp::response& r);
    void finish_read_group(std::uint32_t group);
    void hide_breakpoints(quint64 address, QByteArray& data) const;
    void send_watchpoint(std::uint32_t mode, kind what);
    void rearm();
    void clear_step_breakpoints();
    void clear_leftovers();
    void on_leftover_instruction(const opentm::tm_core::dbgp::response& r, quint64 address);
    bool must_pass(quint64 thread_id) const;
    bool begin_pass(const QList<quint64>& thread_ids, quint64 step_thread = 0, const QList<quint64>& step_targets = {});
    void on_pass_instruction(const opentm::tm_core::dbgp::response& r, std::uint32_t id);
    void on_pass_registers(const opentm::tm_core::dbgp::response& r, std::uint32_t id);
    void run_pass(const QList<quint64>& landings);
    void go_on(const QList<quint64>& thread_ids, quint64 step_thread, const QList<quint64>& step_targets);
    void continue_all(const QList<quint64>& thread_ids);
    void continue_step(QList<quint64> resume_ids, quint64 thread_id, const QList<quint64>& addresses);

    opentm::tm_core::tcp_connection* connection_ = nullptr;
    session_controller*              session_    = nullptr;
    std::uint32_t                    pid_        = 0;
    std::uint32_t                    attached_pid_ = 0;
    bool                             running_    = false;
    std::uint32_t                    next_group_ = 1;

    QHash<std::uint32_t, pending>    pending_;
    QHash<std::uint32_t, read_group> reads_;
    QSet<quint64>                    breakpoints_;
    // what is really there, as the console shows its own trap instruction
    QHash<quint64, QByteArray>       originals_;
    // which threads we stopped, so a step can put back exactly those. the kit acks a partial thread list and then ignores it
    QList<quint64>                   halted_threads_;
    QSet<quint32>                    reported_events_;
    QList<quint32>                   spu_groups_;
    // a resume issued before the group list came back still owes the SPUs.,
    bool                             spu_resume_owed_ = false;
    // step breakpoints are ours, not the users and they are cleared on the stop[
    QSet<quint64>                    step_breakpoints_;

    std::uint64_t                    watch_address_ = 0;
    std::uint32_t                    watch_mode_    = 0;
    // where each stopped thread is, as far as we know
    QHash<quint64, quint64>          stopped_at_;
    // removal is on its way, so there is nothing to get past any more
    QSet<quint64>                    clearing_;
    // breakpoints from before the connection was lost, with the real instruction if it is known
    QHash<quint64, QByteArray> leftovers_;
    QHash<quint64, QByteArray> restoring_;   // the same while the process is attached again
    QSet<quint64>  set_when_restored_;
    std::optional<quint64> leftover_watch_;

    // breakpoints and the watchpoint stop before the instruction, so going on hits
    // them again. they have to be off while that one instruction runs
    std::optional<std::uint64_t>     watch_hit_;           // the thread that is stopped at it
    bool                             watch_lifted_ = false;
    std::optional<std::uint64_t>     lifted_breakpoint_;
    // set while one thread runs that one instruction: where it can land, and what to do then
    struct pass {
        std::uint32_t  id        = 0;
        std::uint64_t  thread_id = 0;
        std::uint64_t  address   = 0;
        QList<quint64> landings;       // empty until it runs
        QList<quint64> threads;        // what to continue afterwards
        std::uint64_t  step_thread = 0;
        QList<quint64> step_targets;   // empty for a plain resume
        std::optional<opentm::tm_core::ppc_insn> insn;
    };
    std::optional<pass>              pass_;
    std::uint32_t                    next_pass_ = 1;
};

} // namespace opentm::tm_ui

Q_DECLARE_METATYPE(opentm::tm_core::dbgp::ppu_registers)
