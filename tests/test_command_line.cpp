#include <tm_dbg/command_line.h>

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

using namespace opentm::tm_ui;
using opentm::tm_core::target_type;

namespace {

command_line read(QStringList args) {
    target_record r;
    r.id = "a"; r.name = "PS3Dev"; r.host = "10.0.0.5"; r.port = 1000; r.type = target_type::cfw_dex;
    args.prepend("opentm_dbg");
    return read_command_line(args, {r}, [](const QString&) { return false; });
}

} // namespace

TEST_CASE("the debugger's command line without a program", "[command_line]") {
    const auto none = read({});
    CHECK(none.error.isEmpty());
    CHECK(none.target.host.isEmpty());
    CHECK(none.startup.is_empty());
    CHECK(none.server.isEmpty());
    CHECK(read({"--target", "ps3dev"}).target.id == "a");
    CHECK(read({"--target", "10.0.0.5"}).target.type == target_type::cfw_dex);
    CHECK(read({"--server", "10.0.0.1:5"}).server == "10.0.0.1:5");
    CHECK(read({"--help"}).help_text.contains("--process"));
    CHECK(read({"--list-targets"}).list_targets);

    CHECK(read({"--target", "PS3Dve"}).error.contains("PS3Dev"));
    CHECK(read({"--type", "ps5", "--target", "1.2.3.4"}).error.contains("ps5"));
    CHECK(read({"--port", "0", "--target", "1.2.3.4"}).error.contains("port"));
    CHECK(read({"--port", "1000"}).error.contains("--target"));
    CHECK(read({"--nonsense"}).error.contains("nonsense"));
    CHECK(read({"--reset"}).error.contains("--load"));
    CHECK(read({"--serve", "."}).error.contains("--load"));
    CHECK(read({"--stop-at-entry"}).error.contains("--load"));
    CHECK(read({"game.self"}).error.contains("--load"));
}

TEST_CASE("a program on the debugger's command line", "[command_line]") {
    const QTemporaryDir dir;
    REQUIRE(QDir(dir.path()).mkpath("build/sub"));
    for (const auto* name : {"build/sub/game.self", "other.self"}) {
        QFile f(dir.filePath(name));
        REQUIRE(f.open(QIODevice::WriteOnly));
    }
    const auto file = dir.filePath("build/sub/game.self");

    const auto plain = read({"--load", file, "--", "two words", "--reset"});
    REQUIRE(plain.startup.load);
    CHECK(plain.error.isEmpty());
    CHECK(plain.startup.load->path == file);
    CHECK(plain.startup.load->host_file == file);
    CHECK(plain.startup.load->serve_dir == dir.filePath("build/sub"));
    CHECK(plain.startup.load->arguments == QStringList{"two words", "--reset"});
    CHECK_FALSE(plain.startup.load->reset);
    CHECK_FALSE(plain.startup.load->stop_at_entry);

    const auto served = read({"--load", file, "--serve", dir.filePath("build"), "--reset", "--stop-at-entry"});
    REQUIRE(served.startup.load);
    CHECK(served.startup.load->path == "/app_home/sub/game.self");
    CHECK(served.startup.load->host_file == file);
    CHECK(served.startup.load->serve_dir == dir.filePath("build"));
    CHECK(served.startup.load->reset);
    CHECK(served.startup.load->stop_at_entry);

    const auto there = read({"--load", "/dev_hdd0/game/X/USRDIR/EBOOT.BIN"});
    REQUIRE(there.startup.load);
    CHECK(there.startup.load->host_file.isEmpty());
    CHECK(there.startup.load->serve_dir.isEmpty());

    CHECK(read({"--load", dir.filePath("none.self")}).error.contains("no file"));
    CHECK(read({"--load", dir.path()}).error.contains("no file"));
    CHECK(read({"--load", dir.filePath("other.self"), "--serve", dir.filePath("build")}).error.contains("--serve"));
    CHECK(read({"--load", file, "--serve", dir.filePath("none")}).error.contains("no directory"));
    CHECK(read({"--load", file, "--process", "game"}).error.contains("do not go together"));
}

TEST_CASE("a running program on the debugger's command line", "[command_line]") {
    const auto process = [](const char* text) { const auto c = read({"--process", text}); REQUIRE(c.startup.attach_to); return *c.startup.attach_to; };
    CHECK(process("0x1000500").fits(0x1000500, "/app_home/a.self"));
    CHECK_FALSE(process("0x1000500").fits(0x1000300, "/app_home/a.self"));
    CHECK(process("16778496").fits(0x1000500, {}));
    CHECK(process("Game").fits(1, "/app_home/game.fake.self"));
    CHECK(process("game.fake").fits(1, "/app_home/game.fake.self"));
    CHECK(process("game.fake.self").fits(1, "/app_home/game.fake.self"));
    CHECK(process("/app_home/game.self").fits(1, "/app_home/game.self"));
    CHECK_FALSE(process("gam").fits(1, "/app_home/game.self"));
    CHECK_FALSE(process("game").fits(1, {}));
    CHECK(read({"--process", "0xzz"}).error.contains("process id"));
    CHECK(read({"--process", ""}).error.contains("needs"));
}
