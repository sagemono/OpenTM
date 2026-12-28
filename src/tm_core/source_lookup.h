#pragma once

#include "dwarf_line.h"
#include "elf_symbols.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace opentm::tm_core {

// "a/b/../c.h" and "a/c.h" are the same file
std::string normal_path(std::string_view path);

// "ns::func" for the C++ name of a function without parameters or templates in the name,
// nothing for what is not such a name
std::optional<std::string> plain_name(std::string_view mangled);

// The functions somebody means by typing a name: "main", "drawFrame", "ns::func" or
// just "func", or the mangled name. An exact match hides the others.
std::vector<const elf_symbol*> functions_named(const symbol_table& symbols, std::string_view name);

// Which files have lines, and where to stop for a line.
class source_index {
public:
    void build(const line_table& lines, const symbol_table& symbols);
    void clear() { files_.clear(); }

    std::vector<std::string> files() const;
    std::vector<std::uint32_t> lines_with_code(const std::string& file) const;

    struct place {
        std::uint32_t              line = 0;    // may be further down than asked for
        std::vector<std::uint64_t> addresses;   // one for each function that has the line
    };
    // the first line with code from `line` on
    std::optional<place> place_for(const std::string& file, std::uint32_t line) const;

private:
    struct code_line {
        std::uint32_t line = 0;
        std::uint64_t function = 0;
        std::uint64_t address = 0;
    };
    struct source_file {
        std::string            name;
        std::vector<code_line> lines;   // sorted
    };
    const source_file* file(const std::string& name) const;

    std::vector<source_file> files_;    // sorted by name
};

} // namespace opentm::tm_core
