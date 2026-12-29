#pragma once

#include <cstdint>
#include <string_view>

namespace opentm::tm_core {

inline constexpr std::uint8_t tty_stream_count = 0x12;

// The channel (0-15) a program writes to is the second byte of the frame's session_b, and channel 0 is
// PPU. The second word of the payload is the process id. Seen on a DEX console:
//   session_b 0x02000080, id 0x01000400  debug agent                        PPU
//   session_b 0x02010080, id 0x01000500  stdout of a PSL1GHT program        PPU (STDERR)
//   session_b 0x02020080, id 0x01000500  stderr of a PSL1GHT program        SPU
// PSL1GHT uses the file number as the channel, so its output is one further than the names say.
constexpr std::uint8_t tty_stream_of(std::uint32_t session_b) noexcept {
    const auto channel = static_cast<std::uint8_t>((session_b >> 16) & 0xffu);
    return channel < 0x10 ? static_cast<std::uint8_t>(channel + 2) : std::uint8_t{0};   // 0x80 is the CP
}

constexpr std::string_view tty_stream_name(std::uint8_t stream) noexcept {
    switch (stream) {
    case 0x00: return "TM";
    case 0x01: return "KERNEL";
    case 0x02: return "PPU";
    case 0x03: return "PPU (STDERR)";
    case 0x04: return "SPU";
    case 0x05: return "USER 1";
    case 0x06: return "USER 2";
    case 0x07: return "USER 3";
    case 0x08: return "USER 4";
    case 0x09: return "USER 5";
    case 0x0a: return "USER 6";
    case 0x0b: return "USER 7";
    case 0x0c: return "USER 8";
    case 0x0d: return "USER 9";
    case 0x0e: return "USER 10";
    case 0x0f: return "USER 11";
    case 0x10: return "USER 12";
    case 0x11: return "USER 13";
    default:   return "";
    }
}

// Whether a program means it as its stdout. The console does not tell which library the program is built with.
enum class tty_program { psl1ght, sdk };

constexpr bool is_program_stdout(std::uint8_t stream, tty_program p) noexcept {
    return p == tty_program::psl1ght ? stream == 0x03 : stream == 0x02 || stream == 0x04;   // the SDK's SPU printf is stdout too
}

} // namespace opentm::tm_core
