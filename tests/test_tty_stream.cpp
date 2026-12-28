#include <catch2/catch_test_macros.hpp>

#include <tm_core/tty_stream.h>
#include <tm_session/frame_dispatcher.h>

#include <string>

namespace core = opentm::tm_core;

namespace {

core::deci3_frame output(std::uint32_t session_b, std::uint32_t pid, const std::string& text) {
    core::deci3_frame f;
    f.direction = core::deci3_direction::target_to_host;
    f.category  = 0x0300;
    f.session_b = session_b;
    for (std::uint32_t word : {0u, pid}) {
        for (int i = 3; i >= 0; --i) f.payload.push_back(static_cast<std::byte>(word >> (8 * i)));
    }
    for (char c : text) f.payload.push_back(static_cast<std::byte>(c));
    return f;
}

} // namespace

TEST_CASE("the stream of a program's output does not depend on its process id", "[tty]") {
    opentm::tm_ui::frame_dispatcher d;
    int     stream = -1;
    QString text;
    QObject::connect(&d, &opentm::tm_ui::frame_dispatcher::tty_stream_text, [&](std::uint8_t s, const QString& t) { stream = s; text = t; });

    for (std::uint32_t pid : {0x01000500u, 0x01010200u, 0x01010400u}) {
        d.on_frame_received(output(0x02010080, pid, "hello from stdout\n"));
        CHECK(core::tty_stream_name(static_cast<std::uint8_t>(stream)) == "PPU (STDERR)");
        CHECK(text == QStringLiteral("hello from stdout\n"));
        d.on_frame_received(output(0x02020080, pid, "hello from stderr\n"));
        CHECK(core::tty_stream_name(static_cast<std::uint8_t>(stream)) == "SPU");
    }
    d.on_frame_received(output(0x02000080, 0x01000400, "agent"));
    CHECK(core::tty_stream_name(static_cast<std::uint8_t>(stream)) == "PPU");
}

TEST_CASE("every tty channel has a stream with a name", "[tty]") {
    CHECK(core::tty_stream_name(core::tty_stream_of(0x02030080)) == "USER 1");
    CHECK(core::tty_stream_name(core::tty_stream_of(0x020f0080)) == "USER 13");
    CHECK(core::tty_stream_name(core::tty_stream_of(0x02800080)) == "TM");
}
