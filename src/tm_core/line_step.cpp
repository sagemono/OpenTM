#include "line_step.h"

#include <deque>
#include <set>
#include <utility>

namespace opentm::tm_core {

namespace {

struct flow {
    enum class through { nothing, address, lr, ctr } to = through::nothing;
    bool          call = false;
    bool          conditional = false;
    std::uint64_t target = 0;
};

std::uint64_t sign_extend(std::uint32_t value, int bits) {
    const auto sign = std::uint64_t{1} << (bits - 1);
    return (std::uint64_t{value} ^ sign) - sign;
}

flow flow_of(std::uint32_t op, std::uint64_t address) {
    flow f;
    const auto primary = op >> 26;
    const bool always  = ((op >> 21) & 0x14) == 0x14;
    if (primary == 18 || primary == 16) {
        f.to          = flow::through::address;
        f.target      = primary == 18 ? sign_extend(op & 0x03fffffc, 26) : sign_extend(op & 0xfffc, 16);
        f.target     += (op & 2) != 0 ? 0 : address;
        f.conditional = primary == 16 && !always;
    } else if (primary == 19 && (((op >> 1) & 0x3ff) == 16 || ((op >> 1) & 0x3ff) == 528)) {
        f.to          = ((op >> 1) & 0x3ff) == 16 ? flow::through::lr : flow::through::ctr;
        f.conditional = !always;
    } else {
        return f;
    }
    f.call = (op & 1) != 0;
    return f;
}

} // namespace

bool code_image::load(const std::string& path, std::string* error) {
    blocks_.clear();
    elf_image elf;
    if (!elf.load(path, error)) return false;
    const auto image = elf.image();
    for (const auto& s : elf.sections()) {
        // debug sections have no address, others without contents no use
        if (s.type != 1 || s.addr == 0 || s.offset > image.size() || s.size > image.size() - s.offset) continue;
        std::vector<std::uint32_t> words(s.size / 4);
        for (std::size_t i = 0; i < words.size(); ++i) {
            for (std::size_t k = 0; k < 4; ++k) words[i] = (words[i] << 8) | std::to_integer<std::uint32_t>(image[s.offset + i * 4 + k]);
        }
        add(s.addr, std::move(words));
    }
    return !blocks_.empty();
}

void code_image::add(std::uint64_t address, std::vector<std::uint32_t> words) { blocks_[address] = std::move(words); }

std::optional<std::uint32_t> code_image::at(std::uint64_t address) const {
    auto it = blocks_.upper_bound(address);
    if (it == blocks_.begin() || (address & 3) != 0) return std::nullopt;
    --it;
    const auto index = (address - it->first) / 4;
    if (index >= it->second.size()) return std::nullopt;
    return it->second[index];
}

// Follows the ways through the function rather than its addresses: GCC puts rare code, which
// saves the return address only there, behind the end of the usual way.
std::optional<frame_layout> frame_at(const code_image& code, const elf_symbol& function, std::uint64_t pc) {
    if (!function.covers(pc)) return std::nullopt;
    struct state { bool known = true; frame_layout at; };
    std::deque<std::pair<std::uint64_t, state>> todo{{function.address, {}}};
    std::set<std::uint64_t> seen;
    std::optional<state> at_jump;   // what a jump through ctr goes to is not known here

    const auto result = [](const state& s) { return s.known ? std::optional(s.at) : std::nullopt; };
    while (!todo.empty() || at_jump) {
        if (todo.empty()) {
            // not reached yet, so it is one of the places a jump through ctr goes to
            auto from = pc;
            const auto ends_before = [&](std::uint64_t address) {
                const auto word = code.at(address);
                if (!word) return true;
                const auto f = flow_of(*word, address);
                return f.to != flow::through::nothing && !f.call && !f.conditional;
            };
            while (function.covers(from - 4) && !seen.contains(from - 4) && !ends_before(from - 4)) from -= 4;
            todo.emplace_back(from, *std::exchange(at_jump, std::nullopt));
        }
        auto [address, s] = todo.front();
        todo.pop_front();
        while (function.covers(address) && seen.insert(address).second) {
            if (address == pc) return result(s);
            const auto word = code.at(address);
            if (!word) break;
            const auto op      = *word;
            const auto primary = op >> 26, rt = (op >> 21) & 31, ra = (op >> 16) & 31, xo = (op >> 1) & 0x3ff;
            const auto low     = static_cast<std::int16_t>(op & 0xffff);

            if (rt == 1 && ra == 1 && ((primary == 62 && (op & 3) == 1) || primary == 37)) {         // stdu, stwu
                s.at.size += static_cast<std::uint64_t>(-std::int64_t{primary == 62 ? low & ~3 : low});
            } else if (rt == 1 && ra == 1 && primary == 31 && (xo == 181 || xo == 183)) {              // stdux, stwux
                s.known = false;
            } else if (rt == 1 && primary == 14) {                                                   // addi
                s.at.size = ra == 1 ? s.at.size - static_cast<std::uint64_t>(std::int64_t{low}) : 0;
            } else if ((rt == 1 && primary == 58 && (op & 3) == 0) || (ra == 1 && primary == 31 && xo == 444)) {   // ld, mr
                s.at.size = 0;
                s.known   = true;
            } else if (primary == 31 && xo == 467 && ((op >> 11) & 0x3ff) == 0x100) {                 // mtlr
                s.at.lr_in_register = true;
            }

            const auto f = flow_of(op, address);
            if (f.call) {
                s.at.lr_in_register = false;
            } else if (f.to != flow::through::nothing) {
                if (f.to == flow::through::address) todo.emplace_back(f.target, s);
                if (f.to == flow::through::ctr) at_jump = s;
                if (!f.conditional) break;
            }
            address += 4;
        }
    }
    return std::nullopt;
}

line_stepper::line_stepper(const code_image& code, const symbol_table& symbols, const line_table& lines, std::function<bool(std::uint64_t)> enter)
    : code_(code), symbols_(symbols), lines_(lines), enter_(std::move(enter)) {}

line_stepper::line_id line_stepper::line_of(std::uint64_t address) const {
    const auto at = lines_.find(address);
    if (!at) return std::nullopt;
    return std::pair{at->file, at->line};
}

std::optional<std::uint64_t> line_stepper::caller_sp(const step_registers& regs) const {
    const auto layout = frame_at(code_, function_, regs.pc);
    if (!layout) return std::nullopt;
    return regs.sp + layout->size;
}

line_stepper::action line_stepper::fail(std::string why) {
    action a;
    a.what = action::kind::failed;
    a.why  = std::move(why);
    return a;
}

line_stepper::action line_stepper::run() const {
    action a;
    a.what = action::kind::run;
    for (const auto& [address, what] : past_.empty() ? stops_ : past_) a.stops.push_back(address);
    return a;
}

line_stepper::action line_stepper::start(mode m, const step_registers& regs) {
    mode_ = m;
    stops_.clear();
    past_.clear();
    const auto* f = symbols_.find(regs.pc);
    if (!f || f->size == 0 || !code_.at(regs.pc)) return fail("the program file does not say which function this is");
    function_  = *f;
    caller_sp_ = caller_sp(regs);
    if (m == mode::out) return to_return_address(regs);
    line_ = line_of(regs.pc);
    if (!line_) return fail("there is no source line here");
    return go_on(regs);
}

// From here to every place where the thread leaves the line. Where a branch goes through a
// register it stops at the branch, as only then the register has its value.
line_stepper::action line_stepper::go_on(const step_registers& regs) {
    using through = flow::through;
    stops_.clear();
    past_.clear();

    const auto here = code_.at(regs.pc);
    if (!here) return fail("there is no code for this address in the program file");
    const auto f    = flow_of(*here, regs.pc);
    const auto skip = regs.pc + 4;
    if (!f.call && f.to != through::nothing) {
        if (f.conditional) stops_[skip] = place::inside;
        if (f.to == through::lr) {
            stops_[regs.lr & ~std::uint64_t{3}] = place::returned;
            return run();
        }
        const auto target = f.to == through::ctr ? regs.ctr & ~std::uint64_t{3} : f.target;
        if (!in_function(target)) return leave_through(target, regs);
        if (f.to == through::ctr) {
            stops_[target] = place::inside;
            return run();
        }
        stops_.clear();
    }
    if (f.call && mode_ == mode::into && f.to != through::address) {
        const auto target = (f.to == through::ctr ? regs.ctr : regs.lr) & ~std::uint64_t{3};
        if (enter_(target)) {
            stops_[target] = place::entered;
            if (f.conditional) stops_[skip] = place::inside;
            return run();
        }
    }

    std::deque<std::uint64_t> todo{regs.pc};
    std::set<std::uint64_t> seen;
    const auto reach = [&](std::uint64_t address) {
        if (in_function(address) && line_of(address) == line_) todo.push_back(address);
        else                                                   stops_.try_emplace(address, place::inside);
    };
    while (!todo.empty()) {
        const auto address = todo.front();
        todo.pop_front();
        if (!seen.insert(address).second) continue;
        const auto word = code_.at(address);
        if (!word) continue;
        const auto way = flow_of(*word, address);
        const bool at_pc = address == regs.pc;
        if (way.to == through::nothing) {
            reach(address + 4);
        } else if (way.call) {
            if (mode_ == mode::into && way.to != through::address && !at_pc) {
                stops_[address] = place::inside;
                continue;
            }
            if (mode_ == mode::into && way.to == through::address && way.target != address + 4 && enter_(way.target)) stops_[way.target] = place::entered;
            reach(address + 4);
        } else if (way.to == through::address && in_function(way.target)) {
            reach(way.target);
            if (way.conditional) reach(address + 4);
        } else {
            stops_[address] = place::inside;
        }
    }
    if (stops_.empty()) return fail("this line never ends");
    return run();
}

// a jump to another function, which returns to our caller
line_stepper::action line_stepper::leave_through(std::uint64_t target, const step_registers& regs) {
    if (mode_ == mode::into && enter_(target)) {
        stops_[target] = place::entered;
        return run();
    }
    return to_return_address(regs);
}

line_stepper::action line_stepper::to_return_address(const step_registers& regs) {
    const auto layout = frame_at(code_, function_, regs.pc);
    if (!layout) return fail("cannot tell where this function returns to");
    if (layout->lr_in_register) {
        stops_[regs.lr & ~std::uint64_t{3}] = place::returned;
        return run();
    }
    action a;
    a.what    = action::kind::read;
    a.address = regs.sp + layout->size + 16;
    return a;
}

line_stepper::action line_stepper::on_memory(std::optional<std::uint64_t> value) {
    if (!value || *value == 0 || (*value & 3) != 0 || *value > 0xffffffffull) return fail("cannot read where this function returns to");
    stops_[*value] = place::returned;
    return run();
}

// Another call of the same function came by. Its thread stands at one of our stops, which
// have to be off until it has moved.
line_stepper::action line_stepper::same_again(const step_registers& regs) {
    past_.clear();
    const auto word = code_.at(regs.pc);
    if (!word) return {};
    const auto f = flow_of(*word, regs.pc);
    if (f.call || f.conditional || f.to == flow::through::nothing) past_[regs.pc + 4] = place::inside;
    if (!f.call && f.to != flow::through::nothing) {
        past_[f.to == flow::through::address ? f.target : (f.to == flow::through::lr ? regs.lr : regs.ctr) & ~std::uint64_t{3}] = place::inside;
    }
    return run();
}

line_stepper::action line_stepper::on_stop(const step_registers& regs) {
    if (!past_.empty()) {
        if (!past_.contains(regs.pc) && !stops_.contains(regs.pc)) return {};
        past_.clear();
        if (!stops_.contains(regs.pc)) return run();
    }
    const auto it = stops_.find(regs.pc);
    if (it == stops_.end() || it->second == place::entered) return {};
    if (it->second == place::returned) return caller_sp_ && regs.sp < *caller_sp_ ? same_again(regs) : action{};

    const auto now = caller_sp(regs);
    if (now && caller_sp_ && *now < *caller_sp_) return same_again(regs);

    const auto row = lines_.find(regs.pc);
    if (row && line_of(regs.pc) != line_) {
        if (lines_.line_starts_at(regs.pc)) return {};
        line_ = line_of(regs.pc);   // in the middle of another line, so on to the next one
    } else if (!row) {
        line_.reset();
    }
    return go_on(regs);
}

} // namespace opentm::tm_core
