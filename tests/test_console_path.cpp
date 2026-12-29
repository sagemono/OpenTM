#include <tm_session/console_path.h>

#include <catch2/catch_test_macros.hpp>

using opentm::tm_ui::is_console_path;

TEST_CASE("a path on the console is told from one of this computer", "[console_path]") {
    for (const auto* p : {"/dev_hdd0/game/a.self", "/dev_usb000/a.self", "/app_home/a.self", "/host_root/a.self"}) CHECK(is_console_path(p));
    for (const auto* p : {"", "a.self", "build/app_home/a.self", "/home/a.self", "/dev/a.self", "/app_home", "C:/dev_hdd0/a.self"}) CHECK_FALSE(is_console_path(p));
}
