#include <tm_session/server_version.h>

#include <catch2/catch_test_macros.hpp>

using namespace opentm::tm_ui;

TEST_CASE("a session server from another build is recognised", "[server_version]") {
    const auto own = QStringLiteral("0123456789ab");
    CHECK(other_server_build({{"commit", own}}, own).isEmpty());
    CHECK(other_server_build({{"commit", "ba9876543210"}}, own) == QStringLiteral("ba9876543210"));
    CHECK(other_server_build({{"commit", "0123456789ab+dirty"}}, own) == QStringLiteral("0123456789ab+dirty"));
    // servers from before the commit was reported
    CHECK(other_server_build({{"build", "Dec 27 2026 17:08:35"}, {"debugger", true}}, own) == QStringLiteral("built Dec 27 2026 17:08:35"));
}

TEST_CASE("no false alarm without a commit to compare", "[server_version]") {
    CHECK(other_server_build({{"commit", "unknown"}}, QStringLiteral("0123456789ab")).isEmpty());
    CHECK(other_server_build({{"commit", "0123456789ab"}}, QStringLiteral("unknown")).isEmpty());
}
