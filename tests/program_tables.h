#pragma once

// Symbol and line tables for a made up program.

#include <catch2/catch_test_macros.hpp>

#include <tm_core/dwarf_line.h>
#include <tm_core/elf_symbols.h>

#include <string>
#include <utility>
#include <vector>

namespace program_tables {

using namespace opentm::tm_core;

inline void put(std::vector<std::byte>& v, std::uint64_t x, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) v.push_back(static_cast<std::byte>((x >> (8 * i)) & 0xff));
}

struct function { std::string name; std::uint64_t address, size; };

// just enough of an ELF: section names, function symbols and their names
inline symbol_table table_of(const std::vector<function>& functions) {
    std::string names(1, '\0');
    std::vector<std::byte> syms(24);
    for (const auto& f : functions) {
        put(syms, names.size(), 4); put(syms, 0x12, 1); put(syms, 0, 1); put(syms, 1, 2);
        put(syms, f.address, 8); put(syms, f.size, 8);
        names += f.name + '\0';
    }
    std::vector<std::byte> elf;
    put(elf, 0x7f454c46, 4); put(elf, 0x02020166, 4); put(elf, 0, 8);
    put(elf, 2, 2); put(elf, 21, 2); put(elf, 1, 4); put(elf, 0, 8); put(elf, 0, 8);
    const auto symtab_at = 64u, strtab_at = symtab_at + static_cast<unsigned>(syms.size()), headers_at = strtab_at + static_cast<unsigned>(names.size());
    put(elf, headers_at, 8); put(elf, 0, 4); put(elf, 64, 2); put(elf, 56, 2); put(elf, 0, 2); put(elf, 64, 2); put(elf, 3, 2); put(elf, 2, 2);
    elf.insert(elf.end(), syms.begin(), syms.end());
    for (char c : names) elf.push_back(static_cast<std::byte>(c));
    const auto header = [&](std::uint32_t type, std::uint64_t at, std::uint64_t size, std::uint32_t link, std::uint64_t each) {
        put(elf, 0, 4); put(elf, type, 4); put(elf, 0, 8); put(elf, 0, 8); put(elf, at, 8); put(elf, size, 8); put(elf, link, 4); put(elf, 0, 4); put(elf, 1, 8); put(elf, each, 8);
    };
    header(0, 0, 0, 0, 0);
    header(2, symtab_at, syms.size(), 2, 24);
    header(3, strtab_at, names.size(), 0, 0);

    symbol_table t;
    std::string error;
    INFO(error);
    REQUIRE(t.parse(elf, &error));
    return t;
}

// a negative line is one that is no good place to stop, 0 is a gap after what came before
inline line_table lines_of(const std::vector<std::pair<std::uint64_t, int>>& rows, const std::string& dir, const std::string& file) {
    std::vector<std::byte> head;
    for (int b : {4, 1, 0xfb, 14, 13, 0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1}) put(head, static_cast<unsigned>(b), 1);
    const auto str = [&](const std::string& s) { for (char c : s) head.push_back(static_cast<std::byte>(c)); put(head, 0, 1); };
    str(dir); put(head, 0, 1); str(file); put(head, 1, 1); put(head, 0, 3);

    std::vector<std::byte> prog;
    int line = 1;
    bool stmt = true;
    for (const auto& [address, wanted] : rows) {
        if (wanted == 0) {
            put(prog, 0, 1); put(prog, 9, 1); put(prog, 2, 1); put(prog, address, 8);
            put(prog, 0, 1); put(prog, 1, 1); put(prog, 1, 1);
            line = 1;
            stmt = true;
            continue;
        }
        put(prog, 0, 1); put(prog, 9, 1); put(prog, 2, 1); put(prog, address, 8);
        const int l = wanted < 0 ? -wanted : wanted;
        for (; line < l; ++line) { put(prog, 3, 1); put(prog, 1, 1); }
        for (; line > l; --line) { put(prog, 3, 1); put(prog, 0x7f, 1); }
        if (stmt != (wanted > 0)) { put(prog, 6, 1); stmt = !stmt; }
        put(prog, 1, 1);
    }
    put(prog, 0, 1); put(prog, 9, 1); put(prog, 2, 1); put(prog, rows.back().first + 4, 8);
    put(prog, 0, 1); put(prog, 1, 1); put(prog, 1, 1);

    std::vector<std::byte> unit;
    put(unit, 2 + 4 + head.size() + prog.size(), 4); put(unit, 2, 2); put(unit, head.size(), 4);
    unit.insert(unit.end(), head.begin(), head.end());
    unit.insert(unit.end(), prog.begin(), prog.end());
    line_table t;
    REQUIRE(t.parse_section(unit));
    return t;
}

} // namespace program_tables
