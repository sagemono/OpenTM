#include <tm_session/target_address.h>

#include <catch2/catch_test_macros.hpp>

using namespace opentm::tm_ui;

TEST_CASE("target address with and without a port", "[target_address]") {
    const auto check = [](const char* text, const char* host, int port) {
        CAPTURE(text);
        const auto a = parse_target_address(QString::fromLatin1(text));
        REQUIRE(a.has_value());
        CHECK(a->host == QLatin1String(host));
        CHECK(a->port == port);
    };
    check("10.0.0.231",       "10.0.0.231", 0);
    check(" 10.0.0.231:1000 ", "10.0.0.231", 1000);
    check("devkit:65535",     "devkit", 65535);
    check("fe80::1",          "fe80::1", 0);
    check("[fe80::1]",        "fe80::1", 0);
    check("[fe80::1]:1000",   "fe80::1", 1000);
}

TEST_CASE("target addresses that make no sense", "[target_address]") {
    for (const auto* text : {"", "  ", ":1000", "host:", "host:0", "host:65536", "host:-1", "host:abc", "[fe80::1", "[]:1000", "[fe80::1]1000"}) {
        CAPTURE(text);
        CHECK_FALSE(parse_target_address(QString::fromLatin1(text)).has_value());
    }
}

TEST_CASE("target address formatting reads back", "[target_address]") {
    CHECK(format_target_address(QStringLiteral("10.0.0.231"), 1000) == QStringLiteral("10.0.0.231:1000"));
    CHECK(format_target_address(QStringLiteral("fe80::1"), 1000) == QStringLiteral("[fe80::1]:1000"));
}
