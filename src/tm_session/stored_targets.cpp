#include "stored_targets.h"

#include <tm_core/target_type.h>

#include <QSettings>
#include <QUuid>
#include <QVariantMap>

namespace opentm::tm_ui {

using opentm::tm_core::target_type_string;
using opentm::tm_core::target_type_from_string;

QString new_target_id() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QVariant to_variant(const target_record& r) {
    QVariantMap m;
    m["id"]              = r.id;
    m["name"]            = r.name;
    m["type"]            = QString::fromUtf8(target_type_string(r.type).data());
    m["host"]            = r.host;
    m["port"]            = r.port;
    m["mac"]             = r.mac;
    m["file_server_dir"] = r.file_server_dir;
    m["home_dir"]        = r.home_dir;
    m["to_default"]      = r.timeouts.default_ms;
    m["to_reset"]        = r.timeouts.reset_ms;
    m["to_connect"]      = r.timeouts.connect_ms;
    m["to_load"]         = r.timeouts.load_ms;
    m["to_status"]       = r.timeouts.status_ms;
    m["to_reconnect"]    = r.timeouts.reconnect_ms;
    m["to_game_port"]    = r.timeouts.game_port_ms;
    m["to_game_exit"]    = r.timeouts.game_exit_ms;
    m["lo_use_elf_stack"]  = r.load.use_elf_stack;
    m["lo_stack_size"]     = static_cast<uint>(r.load.stack_size);
    m["lo_use_elf_prio"]   = r.load.use_elf_priority;
    m["lo_priority"]       = static_cast<uint>(r.load.priority);
    m["lo_wait_bdvd"]      = r.load.wait_for_bdvd;
    m["lo_dbg_module"]     = r.load.enable_debug_module;
    m["lo_ppu_dis"]        = r.load.disable_ppu_debug;
    m["lo_spu_dis"]        = r.load.disable_spu_debug;
    m["lo_extra"]          = r.load.enable_extra_options;
    m["lo_lv2_except"]     = r.load.lv2_exception_handler;
    m["lo_remote_play"]    = r.load.remote_play;
    m["lo_remote_avc"]     = r.load.remote_play_avc;
    m["lo_libprof"]        = r.load.load_libprof;
    m["lo_gcm_debug"]      = r.load.gcm_debug;
    m["lo_smart_capture"]  = r.load.smart_image_capture;
    m["lo_gcm_capture"]    = r.load.gcm_capture_mode;
    m["lo_rsx_prof"]       = r.load.rsx_profiling_tool;
    m["lo_high_mem"]       = r.load.high_memory_footprint;
    m["lo_core_dump"]      = r.load.core_dump;
    m["lo_dump_loc"]       = static_cast<qulonglong>(r.load.core_dump_location);
    m["lo_mat"]            = r.load.memory_access_trap;
    m["lo_game_attr"]      = static_cast<uint>(r.load.game_attribute);
    m["lo_patch_boot"]     = r.load.patch_boot;
    m["lo_paramsfo_map"]   = r.load.paramsfo_mapping;
    m["lo_paramsfo_elfdir"]= r.load.paramsfo_use_elf_dir;
    m["lo_paramsfo_path"]  = r.load.paramsfo_path;
    m["lo_rsx_hud"]        = r.load.rsx_hud;
    m["lo_rsx_hud_on"]     = r.load.rsx_hud_start_on;
    m["lo_trig_ppu"]       = r.load.trig_disable_ppu_exc;
    m["lo_trig_spu"]       = r.load.trig_disable_spu_exc;
    m["lo_trig_rsx"]       = r.load.trig_disable_rsx_exc;
    m["lo_trig_foot"]      = r.load.trig_disable_footswitch;
    m["lo_core_nomem"]     = r.load.corefile_disable_memdump;
    m["lo_exec_restart"]   = r.load.exec_restart_after_dump;
    m["lo_exec_dumpfn"]    = r.load.exec_dump_fn_after_dump;
    m["lo_bootmsg_map"]    = r.load.bootable_msg_mapping;
    m["lo_bootmsg_elfdir"] = r.load.bootable_msg_use_elf_dir;
    m["lo_bootmsg_dir"]    = r.load.bootable_msg_dir;
    m["fs_case"]        = r.force_case_sensitive;
    m["fs_envexp"]      = r.env_var_expansion;
    m["fs_events"]      = r.events_to_log;
    m["fs_logsize"]     = r.file_serving_log_size;
    m["ft_logsize"]     = r.file_trace_log_size;
    m["co_cache_kb"]    = r.console_cache_kb;
    m["ic_auto"]        = r.image_capture_auto;
    m["ic_dir"]         = r.image_capture_dir;
    m["rs_boot_val"]    = static_cast<qulonglong>(r.reset_boot_value);
    m["rs_boot_mask"]   = static_cast<qulonglong>(r.reset_boot_mask);
    m["rs_sys_val"]     = static_cast<qulonglong>(r.reset_system_value);
    m["rs_sys_mask"]    = static_cast<qulonglong>(r.reset_system_mask);
    m["rs_display"]     = r.display_reset_settings;
    m["rs_mode"]        = r.reset_mode;
    m["rs_kind"]        = r.reset_kind;
    return m;
}

target_record from_variant(const QVariant& v) {
    target_record r;
    const auto m = v.toMap();
    r.id   = m.value("id").toString();
    if (r.id.isEmpty()) r.id = new_target_id();   // migrate pre-id settings
    r.name = m.value("name").toString();
    const auto type_str = m.value("type").toString().toStdString();
    if (auto t = target_type_from_string(type_str)) r.type = *t;
    r.host            = m.value("host").toString();
    r.port            = static_cast<quint16>(m.value("port").toUInt());
    r.mac             = m.value("mac").toString();
    r.file_server_dir = m.value("file_server_dir").toString();
    r.home_dir        = m.value("home_dir").toString();
    auto to_int = [&m](const char* k, int fallback) {
        const auto v = m.value(k);
        return v.isValid() ? v.toInt() : fallback;
    };
    r.timeouts.default_ms   = to_int("to_default",   r.timeouts.default_ms);
    r.timeouts.reset_ms     = to_int("to_reset",     r.timeouts.reset_ms);
    r.timeouts.connect_ms   = to_int("to_connect",   r.timeouts.connect_ms);
    r.timeouts.load_ms      = to_int("to_load",      r.timeouts.load_ms);
    r.timeouts.status_ms    = to_int("to_status",    r.timeouts.status_ms);
    r.timeouts.reconnect_ms = to_int("to_reconnect", r.timeouts.reconnect_ms);
    r.timeouts.game_port_ms = to_int("to_game_port", r.timeouts.game_port_ms);
    r.timeouts.game_exit_ms = to_int("to_game_exit", r.timeouts.game_exit_ms);
    auto lo_b = [&m](const char* k, bool d) {const auto v = m.value(k); return v.isValid() ? v.toBool() : d; };
    auto lo_u = [&m](const char* k, quint64 d) {const auto v = m.value(k); return v.isValid() ? v.toULongLong() : d; };
    auto& L = r.load;
    L.use_elf_stack        = lo_b("lo_use_elf_stack", L.use_elf_stack);
    L.stack_size           = static_cast<std::uint32_t>(lo_u("lo_stack_size", L.stack_size));
    L.use_elf_priority     = lo_b("lo_use_elf_prio",  L.use_elf_priority);
    L.priority             = static_cast<std::uint32_t>(lo_u("lo_priority", L.priority));
    L.wait_for_bdvd        = lo_b("lo_wait_bdvd",     L.wait_for_bdvd);
    L.enable_debug_module  = lo_b("lo_dbg_module",    L.enable_debug_module);
    L.disable_ppu_debug    = lo_b("lo_ppu_dis",       L.disable_ppu_debug);
    L.disable_spu_debug    = lo_b("lo_spu_dis",       L.disable_spu_debug);
    L.enable_extra_options = lo_b("lo_extra",         L.enable_extra_options);
    L.lv2_exception_handler= lo_b("lo_lv2_except",    L.lv2_exception_handler);
    L.remote_play          = lo_b("lo_remote_play",   L.remote_play);
    L.remote_play_avc      = lo_b("lo_remote_avc",    L.remote_play_avc);
    L.load_libprof         = lo_b("lo_libprof",       L.load_libprof);
    L.gcm_debug            = lo_b("lo_gcm_debug",     L.gcm_debug);
    L.smart_image_capture  = lo_b("lo_smart_capture", L.smart_image_capture);
    L.gcm_capture_mode     = lo_b("lo_gcm_capture",   L.gcm_capture_mode);
    L.rsx_profiling_tool   = lo_b("lo_rsx_prof",      L.rsx_profiling_tool);
    L.high_memory_footprint= lo_b("lo_high_mem",      L.high_memory_footprint);
    L.core_dump            = lo_b("lo_core_dump",     L.core_dump);
    L.core_dump_location   = lo_u("lo_dump_loc",      L.core_dump_location);
    L.memory_access_trap   = lo_b("lo_mat",           L.memory_access_trap);
    L.game_attribute       = static_cast<std::uint8_t>(lo_u("lo_game_attr", L.game_attribute));
    L.patch_boot           = lo_b("lo_patch_boot",    L.patch_boot);
    auto lo_s = [&m](const char* k, const QString& d) {const auto v = m.value(k); return v.isValid() ? v.toString() : d; };
    L.paramsfo_mapping         = lo_b("lo_paramsfo_map",    L.paramsfo_mapping);
    L.paramsfo_use_elf_dir     = lo_b("lo_paramsfo_elfdir", L.paramsfo_use_elf_dir);
    L.paramsfo_path            = lo_s("lo_paramsfo_path",   L.paramsfo_path);
    L.rsx_hud                  = lo_b("lo_rsx_hud",         L.rsx_hud);
    L.rsx_hud_start_on         = lo_b("lo_rsx_hud_on",      L.rsx_hud_start_on);
    L.trig_disable_ppu_exc     = lo_b("lo_trig_ppu",        L.trig_disable_ppu_exc);
    L.trig_disable_spu_exc     = lo_b("lo_trig_spu",        L.trig_disable_spu_exc);
    L.trig_disable_rsx_exc     = lo_b("lo_trig_rsx",        L.trig_disable_rsx_exc);
    L.trig_disable_footswitch  = lo_b("lo_trig_foot",       L.trig_disable_footswitch);
    L.corefile_disable_memdump = lo_b("lo_core_nomem",      L.corefile_disable_memdump);
    L.exec_restart_after_dump  = lo_b("lo_exec_restart",    L.exec_restart_after_dump);
    L.exec_dump_fn_after_dump  = lo_b("lo_exec_dumpfn",     L.exec_dump_fn_after_dump);
    L.bootable_msg_mapping     = lo_b("lo_bootmsg_map",     L.bootable_msg_mapping);
    L.bootable_msg_use_elf_dir = lo_b("lo_bootmsg_elfdir",  L.bootable_msg_use_elf_dir);
    L.bootable_msg_dir         = lo_s("lo_bootmsg_dir",     L.bootable_msg_dir);
    r.force_case_sensitive  = lo_b("fs_case",    r.force_case_sensitive);
    r.env_var_expansion     = lo_b("fs_envexp",  r.env_var_expansion);
    r.events_to_log         = lo_s("fs_events",  r.events_to_log);
    r.file_serving_log_size = static_cast<int>(lo_u("fs_logsize",  r.file_serving_log_size));
    r.file_trace_log_size   = static_cast<int>(lo_u("ft_logsize",  r.file_trace_log_size));
    r.console_cache_kb      = static_cast<int>(lo_u("co_cache_kb", r.console_cache_kb));
    r.image_capture_auto    = lo_b("ic_auto", r.image_capture_auto);
    r.image_capture_dir     = lo_s("ic_dir",  r.image_capture_dir);
    r.reset_boot_value      = lo_u("rs_boot_val",  r.reset_boot_value);
    r.reset_boot_mask       = lo_u("rs_boot_mask", r.reset_boot_mask);
    r.reset_system_value    = lo_u("rs_sys_val",   r.reset_system_value);
    r.reset_system_mask     = lo_u("rs_sys_mask",  r.reset_system_mask);
    r.display_reset_settings= lo_b("rs_display",   r.display_reset_settings);
    r.reset_mode            = static_cast<int>(lo_u("rs_mode", r.reset_mode));
    r.reset_kind            = static_cast<int>(lo_u("rs_kind", r.reset_kind));
    return r;
}

QList<target_record> read_targets(QSettings& s, bool* without_id) {
    QList<target_record> out;
    const int n = s.beginReadArray("targets");
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        QVariantMap m;
        for (const auto& key : s.childKeys()) m[key] = s.value(key);
        if (without_id && m.value("id").toString().isEmpty()) *without_id = true;
        out << from_variant(m);
    }
    s.endArray();
    return out;
}

QList<target_record> attachable_targets(QSettings& s) {
    auto all = read_targets(s);
    all.removeIf([](const target_record& r) { return r.host.isEmpty() || r.type == opentm::tm_core::target_type::core_dump; });
    return all;
}

void write_targets(QSettings& s, const QList<target_record>& records) {
    s.beginWriteArray("targets");
    int i = 0;
    for (const auto& r : records) {
        s.setArrayIndex(i++);
        const auto m = to_variant(r).toMap();
        for (auto it = m.constBegin(); it != m.constEnd(); ++it) {
            s.setValue(it.key(), it.value());
        }
    }
    s.endArray();
}

} // namespace opentm::tm_ui
