#include "program_tables.h"

#include <tm_core/line_step.h>
#include <tm_core/ppc_stack.h>

#include <map>
#include <set>

using namespace opentm::tm_core;
using namespace program_tables;

namespace {

constexpr std::uint32_t mflr = 0x7c0802a6, mtlr = 0x7c0803a6, blr = 0x4e800020, bctrl = 0x4e800421, bctr = 0x4e800420, nop = 0x60000000;
std::uint32_t low(int v) { return static_cast<std::uint32_t>(v) & 0xffff; }
std::uint32_t stdu(int d) { return 0xf8210001 | low(d); }
std::uint32_t addi(int d) { return 0x38210000 | low(d); }
std::uint32_t save(int d) { return 0xf8010000 | low(d); }      // std r0,d(r1)
std::uint32_t load(int d) { return 0xe8010000 | low(d); }      // ld r0,d(r1)
std::uint32_t b(int d) { return 0x48000000 | (static_cast<std::uint32_t>(d) & 0x03fffffc); }
std::uint32_t bl(int d) { return b(d) | 1; }
std::uint32_t beq(int d) { return 0x41820000 | (low(d) & 0xfffc); }

// Runs the program above the way the console does with the stops of an action.
struct machine {
    code_image   code;
    symbol_table symbols;
    line_table   lines;
    std::map<std::uint64_t, std::uint64_t> memory;
    std::map<std::uint64_t, int> taken;    // how often a conditional branch is still taken
    step_registers r{0x1000, 0xd0001000, 0x0ff0, 0};
    std::uint64_t r0 = 0;
    std::set<std::uint64_t> breakpoints;
    int runs = 0;

    machine() {
        // main: its line 11 calls f and h, 12 and 13 are a loop, 14 calls r, 16 calls through ctr
        code.add(0x1000, {mflr, save(16), stdu(-112), bl(0x2000 - 0x100c), bl(0x4000 - 0x1010), nop, beq(-4), bl(0x5000 - 0x101c), bctrl, addi(112), load(16), mtlr, blr});
        // f saves lr only on its rare way, and that is behind its end
        code.add(0x2000, {stdu(-64), beq(12), addi(64), blr, mflr, save(80), bl(0x3000 - 0x2018), load(80), mtlr, b(0x2008 - 0x2024)});
        code.add(0x3000, {nop, blr});
        code.add(0x4000, {nop, blr});              // no source
        // r calls itself
        code.add(0x5000, {mflr, save(16), stdu(-96), beq(8), bl(-16), nop, addi(96), load(16), mtlr, blr});
        code.add(0x6000, {nop, b(0x3000 - 0x6004)});   // ends with a jump to g
        code.add(0x7000, {nop, bctr, nop, nop, blr});  // a switch
        symbols = table_of({{"main", 0x1000, 0x34}, {"f", 0x2000, 0x28}, {"g", 0x3000, 8}, {"h", 0x4000, 8}, {"r", 0x5000, 0x28}, {"t", 0x6000, 8}, {"s", 0x7000, 0x14}});
        lines = lines_of({{0x1000, 10}, {0x100c, 11}, {0x1014, 12}, {0x1014, -12}, {0x1018, 13}, {0x101c, 14}, {0x1020, 16}, {0x1024, 17}, {0x1034, 0},
                          {0x2000, 20}, {0x2004, 21}, {0x2008, 22}, {0x2010, 21}, {0x2028, 0}, {0x3000, 30}, {0x3008, 0},
                          {0x5000, 50}, {0x500c, 51}, {0x5014, 52}, {0x5018, 53}, {0x5028, 0}, {0x6000, 60}, {0x6008, 0},
                          {0x7000, 70}, {0x7008, 71}, {0x700c, 72}, {0x7014, 0}}, "/src", "x.c");
    }

    void one() {
        const auto op = code.at(r.pc).value_or(nop);
        const auto d  = static_cast<std::int16_t>(op & 0xffff);
        auto next = r.pc + 4;
        if (op == mflr) r0 = r.lr;
        else if (op == mtlr) r.lr = r0;
        else if (op == blr) next = r.lr;
        else if (op == bctr) next = r.ctr;
        else if (op == bctrl) { r.lr = next; next = r.ctr; }
        else if ((op & 0xffff0003) == 0xf8210001) { const auto to = r.sp + static_cast<std::uint64_t>(std::int64_t{d & ~3}); memory[to] = r.sp; r.sp = to; }
        else if ((op >> 16) == 0x3821) r.sp += static_cast<std::uint64_t>(std::int64_t{d});
        else if ((op >> 16) == 0xf801) memory[r.sp + static_cast<std::uint64_t>(d)] = r0;
        else if ((op >> 16) == 0xe801) r0 = memory[r.sp + static_cast<std::uint64_t>(d)];
        else if ((op >> 26) == 18) { if (op & 1) r.lr = next; next = r.pc + static_cast<std::uint64_t>(std::int64_t{static_cast<std::int32_t>((op & 0x03fffffc) << 6) >> 6}); }
        else if ((op >> 26) == 16) { if (taken[r.pc]-- > 0) next = r.pc + static_cast<std::uint64_t>(std::int64_t{d & ~3}); }
        r.pc = next;
    }
    void run_to(std::uint64_t address) { for (int i = 0; i < 1000 && r.pc != address; ++i) one(); REQUIRE(r.pc == address); }

    // the line it ends in, 0 if there is none, -1 if it failed
    int step(line_stepper::mode mode) {
        line_stepper s(code, symbols, lines, [this](std::uint64_t a) { return lines.find(a).has_value(); });
        using kind = line_stepper::action::kind;
        auto a = s.start(mode, r);
        for (runs = 0; a.what == kind::run || a.what == kind::read;) {
            if (a.what == kind::read) {
                a = s.on_memory(memory.contains(a.address) ? std::optional(memory[a.address]) : std::nullopt);
                continue;
            }
            REQUIRE(++runs < 100);
            const std::set<std::uint64_t> stops(a.stops.begin(), a.stops.end());
            CHECK_FALSE(stops.contains(r.pc));    // it would not move at all
            int left = 10000;
            do one(); while (!stops.contains(r.pc) && !breakpoints.contains(r.pc) && --left > 0);
            REQUIRE(left > 0);
            if (breakpoints.contains(r.pc)) break;
            CHECK(s.expects(r.pc));
            a = s.on_stop(r);
        }
        if (a.what == kind::failed) return -1;
        const auto at = lines.find(r.pc);
        return at ? static_cast<int>(at->line) : 0;
    }
    int over() { return step(line_stepper::mode::over); }
    int into() { return step(line_stepper::mode::into); }
    int out() { return step(line_stepper::mode::out); }
};

} // namespace

TEST_CASE("stepping over goes line by line", "[step]") {
    machine m;
    m.taken[0x1018] = 2;   // the loop runs three times
    m.r.ctr = 0x4000;
    m.taken[0x500c] = 1;
    std::vector<int> seen;
    for (int i = 0; i < 11; ++i) seen.push_back(m.over());
    CHECK(seen == std::vector<int>{11, 12, 13, 12, 13, 12, 13, 14, 16, 17, 0});
    CHECK(m.r.pc == 0x0ff0);       // back in the caller
    CHECK(m.r.sp == 0xd0001000);
}

TEST_CASE("stepping into goes to functions with sources only", "[step]") {
    machine m;
    m.r.ctr = 0x3000;
    m.taken[0x500c] = 1;
    CHECK(m.into() == 11);
    CHECK(m.into() == 20);
    CHECK(m.r.pc == 0x2000);

    SECTION("the usual way of f") {
        CHECK(m.into() == 21);
        CHECK(m.into() == 22);
        CHECK(m.into() == 11);      // the rest of the line that called it
        CHECK(m.r.pc == 0x1010);
        CHECK(m.into() == 12);      // h has none
    }
    SECTION("the rare way of f") {
        m.taken[0x2004] = 1;
        CHECK(m.into() == 21);
        CHECK(m.into() == 30);
        CHECK(m.into() == 21);      // back, in the same line
        CHECK(m.r.pc == 0x201c);
        CHECK(m.into() == 22);
        CHECK(m.into() == 11);
    }
    SECTION("through ctr") {
        m.run_to(0x1020);
        CHECK(m.into() == 30);
        CHECK(m.into() == 17);      // the call was the end of its line
    }
}

TEST_CASE("a line that calls its own function stops in the same call", "[step]") {
    machine m;
    m.run_to(0x500c);
    const auto sp = m.r.sp;

    // three calls deep, then it goes back up
    int deep = 0;
    SECTION("over") {
        // let the third call take the branch around
        auto& n = m.taken[0x500c];
        line_stepper s(m.code, m.symbols, m.lines, [](std::uint64_t) { return true; });
        auto a = s.start(line_stepper::mode::over, m.r);
        while (a.what == line_stepper::action::kind::run) {
            REQUIRE(++deep < 50);
            const std::set<std::uint64_t> stops(a.stops.begin(), a.stops.end());
            CHECK_FALSE(stops.contains(m.r.pc));
            do {
                if (m.r.pc == 0x500c) n = m.r.sp <= sp - 2 * 96 ? 1 : 0;
                m.one();
            } while (!stops.contains(m.r.pc));
            a = s.on_stop(m.r);
        }
        CHECK(a.what == line_stepper::action::kind::done);
        CHECK(m.r.pc == 0x5014);
        CHECK(m.r.sp == sp);
        CHECK(deep > 1);
    }
    SECTION("a breakpoint in the deeper call counts") {
        m.breakpoints = {0x500c};
        CHECK(m.over() == 51);
        CHECK(m.r.sp < sp);
    }
}

TEST_CASE("stepping out goes back to the caller from anywhere", "[step]") {
    machine m;
    std::uint64_t at = 0, back = 0x1010;
    SECTION("its first instruction") { at = 0x2000; }
    SECTION("the usual way") { at = 0x2008; }
    SECTION("its last instruction") { at = 0x200c; }
    SECTION("before it saves lr") { at = 0x2010; m.taken[0x2004] = 1; }
    SECTION("after a call") { at = 0x201c; m.taken[0x2004] = 1; }
    SECTION("lr loaded again") { at = 0x2024; m.taken[0x2004] = 1; }
    SECTION("a function without lines") { at = 0x4000; back = 0x1014; }
    m.run_to(at);
    const auto line = m.out();
    CHECK(m.r.pc == back);
    CHECK(line == (back == 0x1010 ? 11 : 12));
    CHECK(m.r.sp == 0xd0001000 - 112);
    CHECK(m.runs == 1);
}

TEST_CASE("a jump to another function is its call and return in one", "[step]") {
    machine m;
    m.r = {0x6000, 0xd0001000, 0x1014, 0};
    SECTION("over") { CHECK(m.over() == 12); }
    SECTION("into") {
        CHECK(m.into() == 30);
        CHECK(m.into() == 12);
    }
}

TEST_CASE("a jump through ctr in a function stays in it", "[step]") {
    machine m;
    m.r = {0x7000, 0xd0001000, 0x1014, 0x700c};
    CHECK(m.over() == 72);
    CHECK(m.over() == 12);
}

TEST_CASE("steps that cannot work say so", "[step]") {
    machine m;
    m.r.pc = 0x4000;
    CHECK(m.over() == -1);     // no line
    m.r = {0x9000, 0xd0001000, 0x1014, 0};
    CHECK(m.out() == -1);      // no function
    m.code.add(0x3000, {b(0), blr});
    m.r.pc = 0x3000;
    CHECK(m.over() == -1);     // for (;;);
}

TEST_CASE("the call stack does not show a caller from an earlier call", "[stack]") {
    machine m;
    m.run_to(0x2008);     // f did not save lr, and the place for it holds something old
    m.memory[0xd0001000 - 112 + 16] = 0x5014;

    const std::uint64_t base = 0xd0000e00;
    std::vector<std::byte> stack;
    m.memory[0xd0001000] = 0;
    for (auto a = base; a < 0xd0001020; a += 8) put(stack, m.memory.contains(a) ? m.memory[a] : 0, 8);

    const auto* f = m.symbols.find(m.r.pc);
    REQUIRE(f);
    const auto layout = frame_at(m.code, *f, m.r.pc);
    REQUIRE(layout);
    CHECK(layout->size == 64);
    CHECK(layout->lr_in_register);
    CHECK(walk_stack(stack, base, m.r.pc, m.r.sp)[1].address == 0x5014);

    auto frames = walk_stack(stack, base, m.r.pc, m.r.sp, layout->size, m.r.lr);
    REQUIRE(frames.size() == 3);
    CHECK(frames[1].address == 0x1010);
    CHECK(frames[1].frame == 0xd0001000 - 112);
    CHECK(frames[2].address == 0x0ff0);

    // without a frame of its own the caller was missing altogether
    m.run_to(0x4000);
    f = m.symbols.find(m.r.pc);
    frames = walk_stack(stack, base, m.r.pc, m.r.sp, frame_at(m.code, *f, m.r.pc)->size, m.r.lr);
    REQUIRE(frames.size() == 3);
    CHECK(frames[1].address == 0x1014);
    CHECK(frames[2].address == 0x0ff0);
}
