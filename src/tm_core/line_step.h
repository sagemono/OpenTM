#pragma once

#include "dwarf_line.h"
#include "elf_image.h"
#include "elf_symbols.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace opentm::tm_core {

// The instructions of a program, read from its file.
class code_image {
public:
    bool load(const std::string& path, std::string* error = nullptr);
    // for the tests
    void add(std::uint64_t address, std::vector<std::uint32_t> words);
    void clear() { blocks_.clear(); }
    bool empty() const noexcept { return blocks_.empty(); }

    std::optional<std::uint32_t> at(std::uint64_t address) const;

private:
    std::map<std::uint64_t, std::vector<std::uint32_t>> blocks_;
};

// Where a function keeps its return address at one of its instructions.
struct frame_layout {
    std::uint64_t size = 0;                // from the stack pointer up to the one of the caller
    bool          lr_in_register = true;   // otherwise it is saved in the frame of the caller
};
std::optional<frame_layout> frame_at(const code_image& code, const elf_symbol& function, std::uint64_t pc);

struct step_registers {
    std::uint64_t pc = 0, sp = 0, lr = 0, ctr = 0;
};

// Steps by source line. The console can only run a thread up to given addresses, so this
// works out all the ways out of a line. Whoever uses it does what the action says and then
// calls on_stop() or on_memory().
class line_stepper {
public:
    enum class mode { into, over, out };
    struct action {
        enum class kind { run, read, done, failed } what = kind::done;
        std::vector<std::uint64_t> stops;         // run: stop at any of these
        std::uint64_t              address = 0;   // read: 8 bytes there
        std::string                why;           // failed
    };

    // enter: is there something to see at this address, so that a step into it should stop
    line_stepper(const code_image& code, const symbol_table& symbols, const line_table& lines, std::function<bool(std::uint64_t)> enter);

    action start(mode m, const step_registers& regs);
    action on_stop(const step_registers& regs);
    action on_memory(std::optional<std::uint64_t> value);
    bool   expects(std::uint64_t address) const { return stops_.contains(address) || past_.contains(address); }

private:
    enum class place { inside, entered, returned };
    using line_id = std::optional<std::pair<std::string, std::uint32_t>>;

    line_id line_of(std::uint64_t address) const;
    bool    in_function(std::uint64_t address) const { return function_.covers(address); }
    std::optional<std::uint64_t> caller_sp(const step_registers& regs) const;
    action  go_on(const step_registers& regs);
    action  leave_through(std::uint64_t target, const step_registers& regs);
    action  to_return_address(const step_registers& regs);
    action  same_again(const step_registers& regs);
    action  run() const;
    static action fail(std::string why);

    const code_image&                  code_;
    const symbol_table&                symbols_;
    const line_table&                  lines_;
    std::function<bool(std::uint64_t)> enter_;

    mode                         mode_ = mode::over;
    elf_symbol                   function_;
    line_id                      line_;
    std::optional<std::uint64_t> caller_sp_;   // tells this call of the function from others
    std::map<std::uint64_t, place> stops_;
    std::map<std::uint64_t, place> past_;      // to get off a stop that another call has hit
};

} // namespace opentm::tm_core
