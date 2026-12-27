#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <optional>

namespace opentm::tm_core {

enum class target_type : std::uint8_t {
    decr_tcp,    // PS3_DEH_TCP   - DECR series. TCP/8530. NETMP+TSMP+DFMP.
    cfw_dex,     // PS3_DBG_DEX   - debug station or retail running CFW/DEX. TCP/1000. NETMP_CFW+TSMP+DFMP
    core_dump,   // PS3_CORE_DUMP - some bs
    unknown,
};

constexpr std::string_view target_type_string(target_type t) noexcept {
    switch (t) {
    case target_type::decr_tcp:  return "PS3_DEH_TCP";
    case target_type::cfw_dex:   return "PS3_DBG_DEX";
    case target_type::core_dump: return "PS3_CORE_DUMP";
    case target_type::unknown:   return "";
    }
    return "";
}

constexpr std::optional<target_type> target_type_from_string(std::string_view s) noexcept {
    if (s == "PS3_DEH_TCP")   return target_type::decr_tcp;
    if (s == "PS3_DBG_DEX")   return target_type::cfw_dex;
    if (s == "PS3_CORE_DUMP") return target_type::core_dump;
    return std::nullopt;
}

// for command lines: the names above in any case, plus the short ones people type
constexpr std::optional<target_type> target_type_from_argument(std::string_view s) noexcept {
    const auto is = [s](std::string_view want) {
        if (s.size() != want.size()) return false;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const char c = (s[i] >= 'A' && s[i] <= 'Z') ? static_cast<char>(s[i] - 'A' + 'a') : s[i];
            if (c != want[i]) return false;
        }
        return true;
    };
    if (is("dex")  || is("cfw_dex")  || is("ps3_dbg_dex")) return target_type::cfw_dex;
    if (is("decr") || is("decr_tcp") || is("ps3_deh_tcp")) return target_type::decr_tcp;
    return std::nullopt;
}

struct target_timeouts {
    int default_ms   = 3000;
    int reset_ms     = 60000;
    int connect_ms   = 30000;
    int load_ms      = 60000;
    int status_ms    = 700;  
    int reconnect_ms = 60000;
    int game_port_ms = 0;    
    int game_exit_ms = 10000;
};

constexpr std::uint16_t default_deci3_port(target_type t) noexcept {
    switch (t) {
    case target_type::decr_tcp: return 8530;
    case target_type::cfw_dex:  return 1000;
    default:                    return 0;
    }
}

// the type that usually listens there, unknown for any other port
constexpr target_type target_type_for_port(std::uint16_t port) noexcept {
    for (const auto t : {target_type::decr_tcp, target_type::cfw_dex}) {
        if (port == default_deci3_port(t)) return t;
    }
    return target_type::unknown;
}

} // namespace opentm::tm_core
