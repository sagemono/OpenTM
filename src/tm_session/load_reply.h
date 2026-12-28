#pragma once

#include <QCoreApplication>
#include <QString>

#include <cstdint>

namespace opentm::tm_ui {

// what the console answers to LOAD_EXT
inline QString load_reply_text(std::uint32_t lv2_status) {
    const auto tr = [](const char* text) { return QCoreApplication::translate("load_reply", text); };
    switch (lv2_status) {
    case 0x00000000: return tr("OK");
    case 0x80010002: return tr("LV2_EPERM (operation not permitted)");
    case 0x80010006: return tr("LV2_ENOENT (file not found)");
    case 0x80010008: return tr("LV2_EACCES (SELF auth / permission denied)");
    case 0x80010009: return tr("LV2_EFAULT");
    case 0x8001000d: return tr("LV2_EAGAIN (resource busy)");
    case 0x8001001d: return tr("LV2_EINVAL");
    case 0x80028f90: return tr("process already running - reset target or terminate the running process first");
    default:         return tr("LV2 status 0x%1").arg(lv2_status, 8, 16, QChar('0'));
    }
}

} // namespace opentm::tm_ui
