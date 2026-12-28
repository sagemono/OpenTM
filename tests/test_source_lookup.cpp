#include "program_tables.h"

#include <tm_core/source_lookup.h>

#include <string>
#include <vector>

using namespace opentm::tm_core;
using namespace program_tables;

namespace {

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
