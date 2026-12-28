#include <catch2/catch_test_macros.hpp>

#include <tm_session/symbol_files.h>

using opentm::tm_ui::elf_names_for;

TEST_CASE("the .elf of a program is looked for under the names a build gives it", "[symbols]") {
    CHECK(elf_names_for("/app_home/game.self") == QStringList{"game.elf"});
    CHECK(elf_names_for("/home/me/game.fake.self") == QStringList{"game.fake.elf", "game.elf"});
    CHECK(elf_names_for("game.v1.2.self") == QStringList{"game.v1.2.elf"});
    CHECK(elf_names_for("/app_home/.fake.self") == QStringList{".fake.elf"});
}
