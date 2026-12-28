#pragma once

#include "target_record.h"

#include <QCoreApplication>
#include <QString>

namespace opentm::tm_ui {

// in the order the original target manager lists them
inline constexpr int reset_kinds[] = {target_record::reset_quick_soft, target_record::reset_quick_hard, target_record::reset_full_soft, target_record::reset_full_hard};
inline constexpr int reset_modes[] = {target_record::reset_debug_mode, target_record::reset_ssm_mode, target_record::reset_release_mode};

inline QString reset_kind_name(int kind) {
    switch (kind) {
    case target_record::reset_quick_soft: return QCoreApplication::translate("reset", "Quick Reset (Soft)");
    case target_record::reset_quick_hard: return QCoreApplication::translate("reset", "Quick Reset (Hard)");
    case target_record::reset_full_hard:  return QCoreApplication::translate("reset", "Full Reset (Hard)");
    default:                              return QCoreApplication::translate("reset", "Full Reset (Soft)");
    }
}

inline QString reset_kind_hint(int kind) {
    switch (kind) {
    case target_record::reset_quick_soft: return QCoreApplication::translate("reset", "Shut the game system down and restart it");
    case target_record::reset_quick_hard: return QCoreApplication::translate("reset", "Restart the game system at once, for when it hangs");
    case target_record::reset_full_hard:  return QCoreApplication::translate("reset", "Restart the whole console at once, for when it hangs");
    default:                              return QCoreApplication::translate("reset", "Shut the whole console down and restart it");
    }
}

inline QString reset_mode_name(int mode) {
    switch (mode) {
    case target_record::reset_ssm_mode:     return QCoreApplication::translate("reset", "System Software Mode");
    case target_record::reset_release_mode: return QCoreApplication::translate("reset", "Release Mode");
    case target_record::reset_advanced:     return QCoreApplication::translate("reset", "Advanced (explicit)");
    default:                                return QCoreApplication::translate("reset", "Debug Mode");
    }
}

// what a load with a reset does to this target
inline QString reset_for_load_text(const target_record& r) {
    const auto what = QStringLiteral("%1, %2").arg(reset_kind_name(r.reset_kind), reset_mode_name(r.reset_mode));
    // only a DECR tells its boot mode, see target_actions::send_load_executable
    const bool can_skip = r.type != opentm::tm_core::target_type::cfw_dex && r.reset_mode == target_record::reset_debug_mode;
    return can_skip ? QCoreApplication::translate("reset", "%1 (skipped if it is in Debug Mode already)").arg(what) : what;
}

} // namespace opentm::tm_ui
