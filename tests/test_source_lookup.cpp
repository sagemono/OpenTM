#include <catch2/catch_test_macros.hpp>

#include <tm_core/source_lookup.h>

#include <string>
#include <vector>

using namespace opentm::tm_core;

namespace {

void put(std::vector<std::byte>& v, std::uint64_t x, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) v.push_back(static_cast<std::byte>((x >> (8 * i)) & 0xff));
}

struct function { std::string name; std::uint64_t address, size; };

// just enough of an ELF: section names, function symbols and their names
symbol_table table_of(const std::vector<function>& functions) {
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

// one sequence of rows; a negative line is one that is no good place to stop
line_table lines_of(const std::vector<std::pair<std::uint64_t, int>>& rows, const std::string& dir, const std::string& file) {
    std::vector<std::byte> head;
    for (int b : {4, 1, 0xfb, 14, 13, 0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1}) put(head, static_cast<unsigned>(b), 1);
    const auto str = [&](const std::string& s) { for (char c : s) head.push_back(static_cast<std::byte>(c)); put(head, 0, 1); };
    str(dir); put(head, 0, 1); str(file); put(head, 1, 1); put(head, 0, 3);

    std::vector<std::byte> prog;
    int line = 1;
    bool stmt = true;
    for (const auto& [address, wanted] : rows) {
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

using addresses = std::vector<std::uint64_t>;

addresses named(const symbol_table& t, std::string_view name) {
    addresses out;
    for (const auto* f : functions_named(t, name)) out.push_back(f->address);
    return out;
}

} // namespace

TEST_CASE("paths with dots name the same file", "[source]") {
    CHECK(normal_path("/a/ppu/librt/../include/x.h") == "/a/ppu/include/x.h");
    CHECK(normal_path("/a//b/./x.c") == "/a/b/x.c");
    CHECK(normal_path("../../newlib/x.c") == "../../newlib/x.c");
    CHECK(normal_path("a/../../x.c") == "../x.c");
    CHECK(normal_path("./x.c") == "x.c");
    CHECK(normal_path("/../x.c") == "/x.c");
    CHECK(normal_path("/a/.hidden/x.c") == "/a/.hidden/x.c");
    CHECK(normal_path("D:/C++/src/main.cpp") == "D:/C++/src/main.cpp");
}

TEST_CASE("C++ names become readable", "[source]") {
    CHECK(plain_name("_Z9drawFramev") == "drawFrame");
    CHECK(plain_name("_ZL9drawFramev") == "drawFrame");
    CHECK(plain_name("_ZN20RSXDebugFontRenderer10printStartEffff") == "RSXDebugFontRenderer::printStart");
    CHECK(plain_name("_ZNK3foo3barEv") == "foo::bar");
    CHECK_FALSE(plain_name("main"));
    CHECK_FALSE(plain_name("_Znwm"));
    CHECK_FALSE(plain_name("_Z99short"));
    CHECK_FALSE(plain_name("_Z"));
}

TEST_CASE("a function is found by what somebody types", "[source]") {
    const auto t = table_of({{"main", 0x1000, 0x40}, {"_Z9drawFramev", 0x2000, 0x40}, {"_ZN4font5printEf", 0x3000, 0x10}, {"_ZN4font5printEi", 0x3010, 0x10}, {"_ZN3app4mainEv", 0x4000, 0x10}, {"._start", 0x5000, 0x10}});
    CHECK(named(t, "main") == addresses{0x1000});   // and not app::main
    CHECK(named(t, "app::main") == addresses{0x4000});
    CHECK(named(t, "drawFrame") == addresses{0x2000});
    CHECK(named(t, "_Z9drawFramev") == addresses{0x2000});
    CHECK(named(t, "font::print") == addresses{0x3000, 0x3010});
    CHECK(named(t, "print") == addresses{0x3000, 0x3010});
    CHECK(named(t, "_start") == addresses{0x5000});
    CHECK(named(t, "rint").empty());
    CHECK(named(t, "").empty());
}

TEST_CASE("a source line has one place to stop in each function", "[source]") {
    const auto symbols = table_of({{"one", 0x1000, 0x20}, {"two", 0x1020, 0x20}});
    // the loop line 11 comes twice in one(), and line 12 is in both
    const auto lines = lines_of({{0x1000, 10}, {0x1004, -11}, {0x1008, 11}, {0x100c, 12}, {0x1010, 11}, {0x1014, 15}, {0x1020, 20}, {0x1024, 12}}, "/src/lib/../inc", "x.h");
    source_index index;
    index.build(lines, symbols);

    const std::string file = "/src/inc/x.h";
    CHECK(index.files() == std::vector<std::string>{file});
    CHECK(index.lines_with_code(file) == std::vector<std::uint32_t>{10, 11, 12, 15, 20});

    auto at = index.place_for(file, 11);
    REQUIRE(at);
    CHECK(at->line == 11);
    CHECK(at->addresses == addresses{0x1008});

    at = index.place_for(file, 12);
    REQUIRE(at);
    CHECK(at->addresses == addresses{0x100c, 0x1024});

    at = index.place_for(file, 13);   // no code there, so the next line that has some
    REQUIRE(at);
    CHECK(at->line == 15);
    CHECK(at->addresses == addresses{0x1014});

    CHECK_FALSE(index.place_for(file, 21));
    CHECK_FALSE(index.place_for("/src/inc/y.h", 10));
    CHECK(lines.find(0x1024)->file == file);
}
