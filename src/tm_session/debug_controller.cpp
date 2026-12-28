#include "debug_controller.h"

#include "session_controller.h"

#include <QStringList>
#include <QTimer>

#include <tm_core/dbgshl_cmd.h>
#include <tm_core/tcp_connection.h>

#include <algorithm>
#include <utility>

namespace opentm::tm_ui {

namespace {

constexpr std::uint16_t kCatDbgp = 0x0200;
// replies carry this on every console, also on a DEX where requests go out with 0x00100000
constexpr std::uint32_t kReplySb = 0x02100000;
// how long one instruction may take before the other threads run as well
constexpr int kPassAloneMs = 500;
// what the console puts in place of an instruction for a breakpoint
const QByteArray kTrap = QByteArray::fromHex("7fe00008");

} // namespace

debug_controller::debug_controller(opentm::tm_core::tcp_connection* conn, session_controller* session, QObject* parent)
    : QObject(parent), connection_(conn), session_(session)
{}

debug_controller::~debug_controller() = default;

QList<quint64> debug_controller::breakpoints() const {
    QList<quint64> out(breakpoints_.begin(), breakpoints_.end());
    std::sort(out.begin(), out.end());
    return out;
}

bool debug_controller::has_breakpoint(std::uint64_t address) const {
    return breakpoints_.contains(address);
}

std::uint32_t debug_controller::send_dbgp(std::uint32_t cmd, const std::vector<std::byte>& body, const pending& p)
{
    using namespace opentm::tm_core;
    if (!connection_ || !session_) return 0;

    const auto seq = session_->next_dbgshl_seq();

    dbgp::request req;
    req.cmd        = cmd & ~dbgshl::reply_bit;
    req.req_id     = seq;
    req.process_id = pid_;
    req.payload    = body;
    const auto bytes = dbgp::encode_request(req);

    deci3_frame f;
    f.direction = deci3_direction::host_to_target;
    f.category  = kCatDbgp;
    f.session_b = session_->dbgshl_sb();
    f.payload.assign(bytes.begin(), bytes.end());

    if (!connection_->send_frame(f)) return 0;
    pending_[seq] = p;
    return seq;
}

void debug_controller::set_process(std::uint32_t pid) {
    if (pid_ == pid) {
        if (attached_pid_ != pid) {
            attach_process();
        } else {
            emit log_message(QStringLiteral("    -- process 0x%1 is already attached").arg(pid, 0, 16));
            refresh_thread_list();
        }
        return;
    }
    const auto was = pid_;
    pid_ = pid;
    forget_state();
    leftovers_.clear();
    leftover_watch_.reset();
    if (was != 0) {
        emit log_message(QStringLiteral("    -- process changed 0x%1 -> 0x%2, dropping breakpoints and thread state").arg(was, 0, 16).arg(pid, 0, 16));
    }
    emit process_changed(pid);
    attach_process();
}

void debug_controller::attach_process() {
    using namespace opentm::tm_core;
    if (pid_ == 0) return;
    // shaped like stop_process, which also carries only the pid in the header
    emit log_message(QStringLiteral("    <- attach process 0x%1").arg(pid_, 0, 16));
    if (send_dbgp(dbgshl::cmd::attach_process, {}, pending{kind::attach, 0, 0, 0}) != 0) {
        attached_pid_ = pid_;
        clear_leftovers();
    }
    refresh_thread_list();
}

void debug_controller::refresh_thread_list() {
    using namespace opentm::tm_core;
    if (pid_ == 0) return;
    send_dbgp(dbgshl::cmd::get_thread_list, {}, pending{kind::thread_list, 0, 0, 0});
}

void debug_controller::forget_state() {
    pending_.clear();
    reads_.clear();
    breakpoints_.clear();
    originals_.clear();
    step_breakpoints_.clear();
    halted_threads_.clear();
    attached_pid_ = 0;
    reported_events_.clear();
    spu_groups_.clear();
    spu_resume_owed_ = false;
    watch_address_ = 0;
    watch_mode_ = 0;
    watch_hit_.reset();
    watch_lifted_ = false;
    lifted_breakpoint_.reset();
    pass_.reset();
    stopped_at_.clear();
    clearing_.clear();
    restoring_.clear();
    set_when_restored_.clear();
    set_running(false);
}

void debug_controller::connection_lost() {
    for (auto address : std::as_const(breakpoints_)) leftovers_.insert(address, originals_.value(address));
    for (auto address : std::as_const(step_breakpoints_)) {
        if (!leftovers_.contains(address)) leftovers_.insert(address, originals_.value(address));
    }
    for (const auto& p : std::as_const(pending_)) {
        // the answer is lost, but it may be there
        if (p.what == kind::set_breakpoint && !leftovers_.contains(p.address)) leftovers_.insert(p.address, originals_.value(p.address));
        if (p.what == kind::set_watchpoint) leftover_watch_ = p.address;
    }
    leftovers_.insert(restoring_);
    if (watch_mode_ != 0) leftover_watch_ = watch_address_;
    forget_state();
}

// The console leaves its traps in the program when a connection ends, and its
// debug agent does not know them any more on the next one. So the instructions
// are written back, but only where a trap is: after a restart another program
// can have the same process id.
void debug_controller::clear_leftovers() {
    using namespace opentm::tm_core;
    restoring_ = std::exchange(leftovers_, {});
    if (!restoring_.isEmpty()) {
        emit log_message(QStringLiteral("    -- looking for %1 breakpoint(s) from before the connection was lost").arg(restoring_.size()));
    }
    for (auto address : restoring_.keys()) {
        send_dbgp(dbgshl::cmd::clear_ppu_breakpoint, dbgp::build_breakpoint_body(address), pending{kind::clear_leftover, address, 0, 0});
        send_dbgp(dbgshl::cmd::read_memory, dbgp::build_read_memory_request_body(chunk_base(address), memory_chunk), pending{kind::leftover_instruction, address, 0, 0});
    }
    if (const auto watch = std::exchange(leftover_watch_, std::nullopt)) {
        send_dbgp(dbgshl::cmd::set_data_watchpoint, dbgp::build_watchpoint_body(*watch, dbgp::watch_off), pending{kind::clear_leftover, *watch, 0, 0});
    }
}

void debug_controller::on_leftover_instruction(const opentm::tm_core::dbgp::response& r, quint64 address) {
    using namespace opentm::tm_core;
    const auto original = restoring_.take(address);
    const auto block    = dbgp::parse_read_memory(r);
    const auto skip     = static_cast<qsizetype>(address - chunk_base(address));
    if (block && r.result_code == 0 && static_cast<qsizetype>(block->data.size()) >= skip + kTrap.size()) {
        const QByteArray now(reinterpret_cast<const char*>(block->data.data()) + skip, kTrap.size());
        if (now == kTrap && original.size() == kTrap.size() && original != kTrap) {
            emit log_message(QStringLiteral("    <- removing the old breakpoint at 0x%1").arg(address, 0, 16));
            write_memory(address, original);
        } else if (now == kTrap) {
            emit log_message(QStringLiteral("    !! an old breakpoint is still at 0x%1, and what was there is not known. Load the program again to get rid of it").arg(address, 0, 16));
        }
    }
    if (set_when_restored_.remove(address)) set_breakpoint(address);
}

void debug_controller::set_running(bool on) {
    if (running_ == on) return;
    running_ = on;
    emit running_changed(running_);
}

void debug_controller::read_memory(quint64 address, quint32 length) {
    using namespace opentm::tm_core;
    if (length == 0) return;
    length = std::min(length, max_read);
    // nothing comes after the last address
    if (const quint64 left = ~address; length - 1 > left) length = static_cast<quint32>(left) + 1;

    const quint64 first  = chunk_base(address);
    const int     chunks = chunk_count(address, length);

    const auto group = next_group_++;
    read_group g;
    g.address     = address;
    g.length      = length;
    g.outstanding = chunks;
    reads_[group] = g;

    for (int i = 0; i < chunks; ++i) {
        const quint64 at = first + static_cast<quint64>(i) * memory_chunk;
        const auto body = dbgp::build_read_memory_request_body(at, memory_chunk);
        if (send_dbgp(dbgshl::cmd::read_memory, body, pending{kind::read_memory, at, 0, group}) == 0) {
            const auto it = reads_.find(group);
            if (it == reads_.end()) return;
            // the chunks that never went out will never answer
            it.value().outstanding = 0;
            finish_read_group(group);
            return;
        }
    }
}

void debug_controller::write_memory(quint64 address, QByteArray data) {
    using namespace opentm::tm_core;
    if (data.isEmpty()) return;
    const std::span<const std::byte> view(reinterpret_cast<const std::byte*>(data.constData()), static_cast<std::size_t>(data.size()));
    const auto body = dbgp::build_write_memory_body(address, view);
    send_dbgp(dbgshl::cmd::write_memory, body, pending{kind::write_memory, address, 0, 0});
}

void debug_controller::read_registers(quint64 thread_id) {
    using namespace opentm::tm_core;
    const auto body = dbgp::build_read_ppu_registers_request_body(thread_id);
    send_dbgp(dbgshl::cmd::read_ppu_registers, body, pending{kind::read_registers, 0, thread_id, 0});
}

void debug_controller::write_gpr(quint64 thread_id, unsigned index, quint64 value) {
    using namespace opentm::tm_core;
    if (index >= dbgp::ppu_gpr_count) return;
    const auto body = dbgp::build_write_ppu_gpr_body(thread_id, index, value);
    send_dbgp(dbgshl::cmd::write_ppu_registers, body, pending{kind::write_registers, 0, thread_id, 0});
}

void debug_controller::set_breakpoint(quint64 address) {
    using namespace opentm::tm_core;
    if (restoring_.contains(address)) {   // or the trap would be taken for the real instruction
        set_when_restored_.insert(address);
        return;
    }
    clearing_.remove(address);
    if (!breakpoints_.contains(address)) {
        send_dbgp(dbgshl::cmd::read_memory, dbgp::build_read_memory_request_body(chunk_base(address), memory_chunk), pending{kind::original_instruction, address, 0, 0});
    }
    const auto body = dbgp::build_breakpoint_body(address);
    send_dbgp(dbgshl::cmd::set_ppu_breakpoint, body, pending{kind::set_breakpoint, address, 0, 0});
}

void debug_controller::clear_breakpoint(quint64 address) {
    using namespace opentm::tm_core;
    if (lifted_breakpoint_ == address) {
        // it is off already, just do not put it back
        lifted_breakpoint_.reset();
        breakpoints_.remove(address);
        originals_.remove(address);
        emit breakpoint_removed(address, 0);
        return;
    }
    const auto body = dbgp::build_breakpoint_body(address);
    if (send_dbgp(dbgshl::cmd::clear_ppu_breakpoint, body, pending{kind::clear_breakpoint, address, 0, 0}) != 0) {
        clearing_.insert(address);
    }
}

void debug_controller::set_watchpoint(quint64 address, quint32 mode) {
    using namespace opentm::tm_core;
    if (!dbgp::is_watch_mode(mode)) return;
    const auto base = dbgp::watch_base(address);
    const auto body = dbgp::build_watchpoint_body(base, mode);
    send_dbgp(dbgshl::cmd::set_data_watchpoint, body, pending{kind::set_watchpoint, base, 0, mode});
}

void debug_controller::clear_watchpoint() {
    if (watch_mode_ == 0) return;
    send_watchpoint(opentm::tm_core::dbgp::watch_off, kind::clear_watchpoint);
    // forgotten right away, so that a stop arriving before the reply does not switch it on again
    watch_mode_ = 0;
    watch_lifted_ = false;
}

void debug_controller::send_watchpoint(std::uint32_t mode, kind what) {
    using namespace opentm::tm_core;
    send_dbgp(dbgshl::cmd::set_data_watchpoint, dbgp::build_watchpoint_body(watch_address_, mode), pending{what, watch_address_, 0, mode});
}

void debug_controller::rearm() {
    using namespace opentm::tm_core;
    if (watch_lifted_) {
        watch_lifted_ = false;
        if (watch_mode_ != 0) send_watchpoint(watch_mode_, kind::toggle_watchpoint);
    }
    if (lifted_breakpoint_) {
        const auto address = *lifted_breakpoint_;
        lifted_breakpoint_.reset();
        send_dbgp(dbgshl::cmd::set_ppu_breakpoint, dbgp::build_breakpoint_body(address), pending{kind::toggle_breakpoint, address, 0, 1});
    }
}

void debug_controller::clear_step_breakpoints() {
    using namespace opentm::tm_core;
    const auto planted = step_breakpoints_;
    step_breakpoints_.clear();
    for (auto address : planted) {
        send_dbgp(dbgshl::cmd::clear_ppu_breakpoint, dbgp::build_breakpoint_body(address), pending{kind::clear_step_breakpoint, address, 0, 0});
    }
    if (!planted.isEmpty()) {
        emit log_message(QStringLiteral("    <- cleared %1 step breakpoint(s)").arg(planted.size()));
    }
}

bool debug_controller::must_pass(quint64 thread_id) const {
    if (watch_mode_ != 0 && watch_hit_ == thread_id) return true;
    const auto at = stopped_at_.constFind(thread_id);
    return at != stopped_at_.cend() && breakpoints_.contains(*at) && !clearing_.contains(*at);
}

// If one of the threads is stopped at a breakpoint or at the watchpoint, runs its
// next instruction with that off and the other threads held. on_stop_event goes on
// from there, which also gets the next such thread its turn.
bool debug_controller::begin_pass(const QList<quint64>& thread_ids, quint64 step_thread, const QList<quint64>& step_targets) {
    using namespace opentm::tm_core;
    quint64 thread = 0;
    if (step_thread != 0 && must_pass(step_thread)) {
        thread = step_thread;
    } else {
        for (auto id : thread_ids) {
            if (must_pass(id)) { thread = id; break; }
        }
    }
    if (thread == 0) return false;

    pass p;
    p.id           = next_pass_++;
    p.thread_id    = thread;
    p.address      = stopped_at_.value(thread);
    p.threads      = thread_ids;
    p.step_thread  = step_thread;
    p.step_targets = step_targets;

    // off first, or the console shows a trap in place of the instruction
    if (breakpoints_.contains(p.address) && !clearing_.contains(p.address)) {
        if (send_dbgp(dbgshl::cmd::clear_ppu_breakpoint, dbgp::build_breakpoint_body(p.address), pending{kind::toggle_breakpoint, p.address, 0, 0}) == 0) {
            return false;
        }
        lifted_breakpoint_ = p.address;
    }
    const auto base = chunk_base(p.address);
    if (send_dbgp(dbgshl::cmd::read_memory, dbgp::build_read_memory_request_body(base, memory_chunk), pending{kind::pass_instruction, p.address, thread, p.id}) == 0) {
        return false;
    }
    pass_ = p;
    set_running(true);
    return true;
}

void debug_controller::on_pass_instruction(const opentm::tm_core::dbgp::response& r, std::uint32_t id) {
    using namespace opentm::tm_core;
    if (!pass_ || pass_->id != id) return;
    const auto address = pass_->address;

    const auto block = dbgp::parse_read_memory(r);
    const auto skip  = address - chunk_base(address);
    if (!block || r.result_code != 0 || block->data.size() < skip + ppc_disassembler::insn_size) {
        run_pass({});
        return;
    }
    const std::span<const std::byte> word(block->data.data() + skip, ppc_disassembler::insn_size);
    const auto insn = ppc_disassembler{}.disassemble_one(word, address);
    if (!insn || !insn->valid || !insn->is_branch) {
        run_pass({address + 4});
        return;
    }
    if (insn->branch_target) {
        run_pass(insn->is_conditional ? QList<quint64>{*insn->branch_target, address + 4} : QList<quint64>{*insn->branch_target});
        return;
    }
    // it goes where lr or ctr says
    pass_->insn = insn;
    if (send_dbgp(dbgshl::cmd::read_ppu_registers, dbgp::build_read_ppu_registers_request_body(pass_->thread_id), pending{kind::pass_registers, 0, pass_->thread_id, id}) == 0) {
        run_pass({});
    }
}

void debug_controller::on_pass_registers(const opentm::tm_core::dbgp::response& r, std::uint32_t id) {
    using namespace opentm::tm_core;
    if (!pass_ || pass_->id != id || !pass_->insn) return;
    const auto insn = *pass_->insn;
    const auto regs = dbgp::parse_ppu_registers(r);
    const bool lr   = insn.through == ppc_insn::indirect::via_lr;
    if (!regs || insn.through == ppc_insn::indirect::none || !regs->has_spr(lr ? dbgp::spr_lr : dbgp::spr_ctr)) {
        run_pass({});
        return;
    }
    QList<quint64> landings{(lr ? regs->lr : regs->ctr) & ~quint64{3}};
    if (insn.is_conditional) landings.append(insn.address + 4);
    run_pass(landings);
}

void debug_controller::run_pass(const QList<quint64>& landings) {
    using namespace opentm::tm_core;
    const auto thread  = pass_->thread_id;
    const auto address = pass_->address;

    if (watch_mode_ != 0 && watch_hit_ == thread) {
        send_watchpoint(dbgp::watch_off, kind::toggle_watchpoint);
        watch_lifted_ = true;
        watch_hit_.reset();
    }
    // a branch to itself lands on its own breakpoint, and that is where it has to stop
    if (landings.size() == 1 && landings.first() == address && lifted_breakpoint_) {
        lifted_breakpoint_.reset();
        send_dbgp(dbgshl::cmd::set_ppu_breakpoint, dbgp::build_breakpoint_body(address), pending{kind::toggle_breakpoint, address, 0, 1});
    }

    if (landings.isEmpty()) {
        const auto p = *pass_;
        pass_.reset();
        emit log_message(QStringLiteral("    !! cannot tell where 0x%1 goes, so what stopped the thread there stays off until the next stop").arg(address, 0, 16));
        stopped_at_.remove(thread);
        go_on(p.threads, p.step_thread, p.step_targets);
        return;
    }

    for (auto landing : landings) {
        if (landing == address || breakpoints_.contains(landing)) continue;
        if (send_dbgp(dbgshl::cmd::step_ppu_thread, dbgp::build_step_body(landing, thread), pending{kind::step, landing, thread, 0}) != 0) {
            step_breakpoints_.insert(landing);
        }
    }
    pass_->landings = landings;
    stopped_at_.remove(thread);

    const std::uint64_t one[] = {thread};
    send_dbgp(dbgshl::cmd::continue_ppu_thread, dbgp::build_thread_id_list_body(one), pending{kind::resume, 0, thread, 0});

    // a system call may wait for another thread, which is held right now
    const auto id = pass_->id;
    QTimer::singleShot(kPassAloneMs, this, [this, id] {
        if (!pass_ || pass_->id != id) return;
        QList<quint64> ids;
        for (auto t : pass_->threads) {
            if (!must_pass(t)) ids.append(t);
        }
        if (!ids.contains(pass_->thread_id)) ids.append(pass_->thread_id);
        if (ids.size() < 2) return;
        for (auto t : ids) stopped_at_.remove(t);
        const std::vector<std::uint64_t> list(ids.begin(), ids.end());
        send_dbgp(dbgshl::cmd::continue_ppu_thread, dbgp::build_thread_id_list_body(list), pending{kind::resume, 0, 0, 0});
    });
}

void debug_controller::go_on(const QList<quint64>& thread_ids, quint64 step_thread, const QList<quint64>& step_targets) {
    if (begin_pass(thread_ids, step_thread, step_targets)) return;
    if (step_targets.isEmpty()) {
        continue_all(thread_ids);
    } else {
        continue_step(thread_ids, step_thread, step_targets);
    }
}

void debug_controller::resume(QList<quint64> thread_ids) {
    if (thread_ids.isEmpty()) return;
    if (pass_) {
        // already on the way, just go on differently afterwards
        pass_->threads = thread_ids;
        pass_->step_thread = 0;
        pass_->step_targets.clear();
        return;
    }
    go_on(thread_ids, 0, {});
}

void debug_controller::continue_all(const QList<quint64>& thread_ids) {
    using namespace opentm::tm_core;
    watch_hit_.reset();
    for (auto id : thread_ids) stopped_at_.remove(id);
    if (spu_groups_.isEmpty()) {
        refresh_thread_list();
    }
    const std::vector<std::uint64_t> ids(thread_ids.begin(), thread_ids.end());
    const auto body = dbgp::build_thread_id_list_body(ids);
    if (send_dbgp(dbgshl::cmd::continue_ppu_thread, body, pending{kind::resume, 0, 0, 0}) != 0) {
        halted_threads_.clear();
        set_running(true);
    }
    if (spu_groups_.isEmpty()) {
        // the list is still on its way so contineeu them the moment it lands
        spu_resume_owed_ = true;
        emit log_message(QStringLiteral("    -- waiting on the SPU group list to resume them"));
    }
    for (auto group : spu_groups_) {
        emit log_message(QStringLiteral("    <- continue SPU group 0x%1").arg(group, 0, 16));
        send_dbgp(dbgshl::cmd::continue_spu_group, dbgp::build_spu_group_body(group), pending{kind::spu_resume, group, 0, 0});
    }
}

void debug_controller::halt(QList<quint64> thread_ids) {
    using namespace opentm::tm_core;
    if (thread_ids.isEmpty()) return;
    const std::vector<std::uint64_t> ids(thread_ids.begin(), thread_ids.end());
    const auto body = dbgp::build_thread_id_list_body(ids);
    if (send_dbgp(dbgshl::cmd::stop_ppu_thread, body, pending{kind::halt, 0, 0, 0}) != 0) {
        halted_threads_ = thread_ids;
    }
}

void debug_controller::step_to(quint64 thread_id, quint64 address) {
    step_to_any(thread_id, QList<quint64>{address});
}

void debug_controller::step_to_any(quint64 thread_id, QList<quint64> addresses, QList<quint64> others) {
    if (addresses.isEmpty()) return;
    if (pass_) {
        emit log_message(QStringLiteral("    !! step: the last request is still running"));
        return;
    }
    auto resume_ids = halted_threads_;
    for (auto id : others) {
        if (!resume_ids.contains(id)) resume_ids.append(id);
    }
    if (!resume_ids.contains(thread_id)) resume_ids.append(thread_id);
    go_on(resume_ids, thread_id, addresses);
}

void debug_controller::continue_step(QList<quint64> resume_ids, quint64 thread_id, const QList<quint64>& addresses) {
    using namespace opentm::tm_core;

    // one request per address, the same way breakpoints are set
    int planted = 0;
    for (auto address : addresses) {
        if (breakpoints_.contains(address)) {
            ++planted;   // stops there anyway, and clearing ours would take the user's away
            continue;
        }
        const auto body = dbgp::build_step_body(address, thread_id);
        if (send_dbgp(dbgshl::cmd::step_ppu_thread, body, pending{kind::step, address, thread_id, 0}) == 0) {
            continue;
        }
        step_breakpoints_.insert(address);
        ++planted;
    }
    if (planted == 0) {
        emit log_message(QStringLiteral("    !! step: no breakpoint could be planted"));
        return;
    }

    QStringList where;
    for (auto a : addresses) where << QStringLiteral("0x%1").arg(a, 0, 16);
    emit log_message(QStringLiteral("    <- step thread 0x%1 to %2").arg(thread_id, 0, 16).arg(where.join(QStringLiteral(", "))));

    // once it runs, the thread is no longer at the access it was stopped at
    if (watch_hit_ && resume_ids.contains(*watch_hit_)) watch_hit_.reset();
    for (auto id : resume_ids) stopped_at_.remove(id);

    const std::vector<std::uint64_t> ids(resume_ids.begin(), resume_ids.end());
    const auto cont = dbgp::build_thread_id_list_body(ids);
    emit log_message(QStringLiteral("    <- continue %1 thread(s) for the step").arg(resume_ids.size()));
    if (send_dbgp(dbgshl::cmd::continue_ppu_thread, cont, pending{kind::resume, 0, thread_id, 0}) != 0) {
        set_running(true);
    }
}

void debug_controller::hide_breakpoints(quint64 address, QByteArray& data) const {
    for (auto it = originals_.cbegin(); it != originals_.cend(); ++it) {
        if (it.key() < address || it.key() - address + 4 > static_cast<quint64>(data.size())) continue;
        const auto at = static_cast<qsizetype>(it.key() - address);
        if (data.mid(at, 4) == kTrap) data.replace(at, 4, it.value());
    }
}

void debug_controller::finish_read_group(std::uint32_t group) {
    const auto it = reads_.find(group);
    if (it == reads_.end()) return;
    const auto g = it.value();
    reads_.erase(it);

    QByteArray out;
    out.reserve(static_cast<int>(g.length));
    const quint64 first = chunk_base(g.address);
    for (quint64 at = first; out.size() < static_cast<int>(g.length); at += memory_chunk) {
        const auto chunk = g.chunks.value(at);
        if (chunk.isEmpty()) break;   // stop at the first gap, keep what we have
        const int skip = (at < g.address) ? static_cast<int>(g.address - at) : 0;
        if (skip >= chunk.size()) break;
        const int take = std::min<int>(chunk.size() - skip, static_cast<int>(g.length) - out.size());
        if (take <= 0) break;
        out.append(chunk.constData() + skip, take);
    }
    if (out.isEmpty()) {
        emit memory_read_failed(g.address, g.last_status);
        return;
    }
    hide_breakpoints(g.address, out);
    emit memory_ready(g.address, out);
}

void debug_controller::on_memory_chunk(const opentm::tm_core::dbgp::response& r, const pending& p)
{
    using namespace opentm::tm_core;
    const auto it = reads_.find(p.group);
    if (it == reads_.end()) return;
    auto& g = it.value();

    const auto block = dbgp::parse_read_memory(r);
    if (!block || r.result_code != 0) {
        g.last_status = r.result_code;
    } else if (block->address != p.address) {
        emit log_message(QStringLiteral("    !! chunk echo mismatch: asked 0x%1, got 0x%2").arg(p.address, 0, 16).arg(block->address, 0, 16));
        g.chunks.insert(p.address, QByteArray(reinterpret_cast<const char*>(block->data.data()), static_cast<int>(block->data.size())));
    } else {
        g.chunks.insert(block->address, QByteArray(reinterpret_cast<const char*>(block->data.data()), static_cast<int>(block->data.size())));
    }
    if (--g.outstanding <= 0) finish_read_group(p.group);
}

void debug_controller::on_stop_event(const opentm::tm_core::dbgp::response& r) {
    using namespace opentm::tm_core;
    const auto ev = dbgp::parse_stop_event(r);
    if (!ev) return;

    if (dbgp::is_spu_event(ev->reason) && ev->spu_group != 0) {
        if (!spu_groups_.contains(ev->spu_group)) {
            spu_groups_.append(ev->spu_group);
            if (running_) {
                emit log_message(QStringLiteral("    <- continue new SPU group 0x%1").arg(ev->spu_group, 0, 16));
                send_dbgp(dbgshl::cmd::continue_spu_group, dbgp::build_spu_group_body(ev->spu_group), pending{kind::spu_resume, ev->spu_group, 0, 0});
            }
        }
    }

    if (ev->reason == dbgp::event_process_created || ev->reason == dbgp::event_process_exit
        || ev->reason == dbgp::event_process_killed) {
        emit log_message(QStringLiteral("    >> process 0x%1 %2").arg(r.process_id, 0, 16).arg(ev->reason == dbgp::event_process_created ? QStringLiteral("created") : QStringLiteral("ended")));
        if (ev->reason != dbgp::event_process_created && r.process_id == pid_) {
            pass_.reset();
            lifted_breakpoint_.reset();
        }
        emit process_list_stale();
        return;
    }

    if (!dbgp::is_ppu_thread_stop(ev->reason)) {
        if (!reported_events_.contains(ev->reason)) {
            reported_events_.insert(ev->reason);
            emit log_message(QStringLiteral("    >> debug event reason 0x%1 (not a thread stop; further ones not logged)").arg(ev->reason, 0, 16));
        }
        return;
    }

    if (pid_ != 0 && r.process_id != pid_) {
        emit log_message(QStringLiteral("    -- process 0x%1 stopped (%2), but the debugger is on 0x%3").arg(r.process_id, 0, 16).arg(QString::fromLatin1(dbgp::stop_reason_name(ev->reason))).arg(pid_, 0, 16));
        return;
    }

    rearm();
    const auto done = pass_;
    pass_.reset();
    stopped_at_[ev->thread_id] = ev->address;
    // only our own detour, unless it ended where somebody wants to stop
    const bool passed = done && ev->reason == dbgp::stop_reason_breakpoint && ev->thread_id == done->thread_id
                        && done->landings.contains(ev->address) && !breakpoints_.contains(ev->address)
                        && !(done->step_thread == ev->thread_id && done->step_targets.contains(ev->address));

    if (!passed) {
        set_running(false);
        emit log_message(QStringLiteral("    >> stop event: thread 0x%1 at 0x%2 reason 0x%3 (%4)").arg(ev->thread_id, 0, 16).arg(ev->address, 0, 16).arg(ev->reason, 0, 16).arg(QString::fromLatin1(dbgp::stop_reason_name(ev->reason))));
        if (ev->reason == dbgp::stop_reason_alignment) {
            emit log_message(QStringLiteral("    -- the access was to 0x%1").arg(ev->fault_address, 0, 16));
        }
    }

    // a step plants a breakpoint at every place the thread could land, so clear all of them, not just the one that fired
    // the rest r live traps
    clear_step_breakpoints();

    if (passed) {
        go_on(done->threads, done->step_thread, done->step_targets);
        return;
    }
    if (ev->reason == dbgp::stop_reason_watchpoint) watch_hit_ = ev->thread_id;

    emit thread_stopped(ev->thread_id, ev->address, ev->reason);
}

void debug_controller::on_frame_received(opentm::tm_core::deci3_frame f) {
    using namespace opentm::tm_core;
    if (f.category != kCatDbgp) return;
    if (!session_ || f.session_b != kReplySb) return;
    if (f.payload.size() < dbgp::response_header_size) return;
    if ((std::to_integer<std::uint8_t>(f.payload[0]) & 0x80) == 0) return;

    const std::span<const std::byte> view(f.payload.data(), f.payload.size());
    const auto r = dbgp::decode_response(view);
    if (!r) return;

    if (r->cmd == dbgshl::cmd::stop_event) {
        on_stop_event(*r);
        return;
    }

    const auto it = pending_.find(r->req_id);
    if (it == pending_.end()) return;
    const auto p = it.value();
    pending_.erase(it);

    switch (p.what) {
    case kind::read_memory:
        on_memory_chunk(*r, p);
        break;
    case kind::write_memory:
        emit memory_written(p.address, r->result_code);
        break;
    case kind::read_registers: {
        const auto regs = dbgp::parse_ppu_registers(*r);
        if (!regs) break;
        // a thread that waits in a system call comes without lr, and its pc is no place it stopped at
        if (!running_ && regs->has_spr(dbgp::spr_pc) && regs->has_spr(dbgp::spr_lr)) stopped_at_[p.thread_id] = regs->pc;
        emit registers_ready(p.thread_id, *regs);
        break;
    }
    case kind::write_registers:
        emit registers_written(p.thread_id, r->result_code);
        break;
    case kind::set_breakpoint:
        if (r->result_code == 0 || r->result_code == 0xffffffffu) {
            breakpoints_.insert(p.address);
        }
        emit breakpoint_added(p.address, r->result_code);
        break;
    case kind::clear_breakpoint:
        clearing_.remove(p.address);
        if (r->result_code == 0) {
            breakpoints_.remove(p.address);
            originals_.remove(p.address);
        }
        emit breakpoint_removed(p.address, r->result_code);
        break;
    case kind::clear_step_breakpoint:
    case kind::clear_leftover:
        break;
    case kind::leftover_instruction:
        on_leftover_instruction(*r, p.address);
        break;
    case kind::set_watchpoint:
        if (r->result_code == 0) {
            watch_address_ = p.address;
            watch_mode_    = p.group;
        }
        emit watchpoint_changed(p.address, p.group, r->result_code);
        break;
    case kind::clear_watchpoint:
        emit watchpoint_changed(p.address, 0, r->result_code);
        break;
    case kind::toggle_watchpoint:
        if (r->result_code != 0) {
            emit log_message(QStringLiteral("    !! could not switch the watchpoint at 0x%1 (0x%2)").arg(p.address, 0, 16).arg(r->result_code, 8, 16, QChar('0')));
        }
        break;
    case kind::toggle_breakpoint:
        if (r->result_code == 0) break;
        emit log_message(QStringLiteral("    !! could not switch the breakpoint at 0x%1 %2 (0x%3)").arg(p.address, 0, 16).arg(p.group != 0 ? QStringLiteral("on again") : QStringLiteral("off")).arg(r->result_code, 8, 16, QChar('0')));
        if (p.group != 0 && r->result_code != 0xffffffffu) {
            breakpoints_.remove(p.address);
            emit breakpoint_removed(p.address, 0);
        }
        break;
    case kind::original_instruction: {
        const auto block = dbgp::parse_read_memory(*r);
        const auto skip  = p.address - chunk_base(p.address);
        if (!block || r->result_code != 0 || block->data.size() < skip + 4) break;
        const QByteArray word(reinterpret_cast<const char*>(block->data.data() + skip), 4);
        if (word != kTrap) originals_[p.address] = word;   // a trap is a breakpoint from an earlier session
        break;
    }
    case kind::pass_instruction:
        on_pass_instruction(*r, p.group);
        break;
    case kind::pass_registers:
        on_pass_registers(*r, p.group);
        break;
    case kind::spu_resume:
        emit log_message(r->result_code == 0 ? QStringLiteral("    >> SPU group 0x%1 running").arg(p.address, 0, 16) : QStringLiteral("    !! SPU group 0x%1 would not continue (0x%2)").arg(p.address, 0, 16).arg(r->result_code, 8, 16, QChar('0')));
        break;
    case kind::thread_list: {
        const auto list = dbgp::parse_thread_list(*r);
        if (list) {
            spu_groups_.clear();
            for (auto g : list->spu_thread_group_ids) spu_groups_.append(g);
            if (!spu_groups_.isEmpty()) {
                emit log_message(QStringLiteral("    -- %1 SPU thread group(s) in this process").arg(spu_groups_.size()));
            }
            if (spu_resume_owed_ && !spu_groups_.isEmpty()) {
                spu_resume_owed_ = false;
                for (auto group : spu_groups_) {
                    emit log_message(QStringLiteral("    <- continue SPU group 0x%1 (deferred)").arg(group, 0, 16));
                    send_dbgp(dbgshl::cmd::continue_spu_group, dbgp::build_spu_group_body(group), pending{kind::spu_resume, group, 0, 0});
                }
            }
        }
        break;
    }
    case kind::attach:
        emit log_message(r->result_code == 0 ? QStringLiteral("    >> attached to the process") : QStringLiteral("    !! attach refused (0x%1) - the body shape is probably wrong").arg(r->result_code, 8, 16, QChar('0')));
        break;
    case kind::resume:
        if (r->result_code != 0) {
            emit log_message(QStringLiteral("    !! continue refused (0x%1)").arg(r->result_code, 8, 16, QChar('0')));
            set_running(false);
            if (pass_) stopped_at_[pass_->thread_id] = pass_->address;
            pass_.reset();
            rearm();
            clear_step_breakpoints();
        }
        break;
    case kind::halt:
        if (r->result_code == 0) {
            pass_.reset();
            rearm();
            clear_step_breakpoints();
            set_running(false);
        }
        emit halt_finished(r->result_code);
        break;
    case kind::step:
        emit log_message(QStringLiteral("    >> step breakpoint at 0x%1 %2").arg(p.address, 0, 16).arg(r->result_code == 0 ? QStringLiteral("planted") : QStringLiteral("REFUSED (0x%1)").arg(r->result_code, 8, 16, QChar('0'))));
        break;
    }
}

} // namespace opentm::tm_ui
