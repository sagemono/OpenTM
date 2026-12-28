#pragma once

#include "wol.h"

#include <QString>

#include <optional>

namespace opentm::tm_core {
    
// Finds the MAC in `ip neigh` / `arp -n` output.
std::optional<mac_address> mac_from_arp_output(const QString& out);

std::optional<mac_address> arp_lookup(const QString& ipv4);

} // namespace opentm::tm_core
