add_executable(tm_core_tests
    test_main.cpp
    test_deci3_codec.cpp
    test_dfmp_codec.cpp
    test_drfp_codec.cpp
    test_dbgp_codec.cpp
    test_debug_controller.cpp
    test_pass_breakpoint.cpp
    test_ppc_disasm.cpp
    test_ppc_stack.cpp
    test_elf_symbols.cpp
    test_dwarf_line.cpp
    test_source_lookup.cpp
    test_line_step.cpp
    test_tsmp_codec.cpp
    test_target_type.cpp
    test_sft_settings.cpp
    test_load_options_codec.cpp
    test_target_record_codec.cpp
    test_target_address.cpp
    test_server_version.cpp
    test_symbol_files.cpp
    test_wol.cpp
    test_cp_client.cpp
    test_dcmp_codec.cpp
    test_host_path_policy.cpp
    test_remote_session.cpp
    test_load_after_reset.cpp
    test_tty_stream.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_server/rpc_server.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_server/rpc_server.h
    test_rpc_server.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_tray/owner_link.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_tray/owner_link.h
    test_exit_behaviour.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_ui/target_properties_xml.cpp
    test_target_properties_xml.cpp
    test_stored_targets.cpp
)

set_target_properties(tm_core_tests PROPERTIES AUTOMOC ON)

target_link_libraries(tm_core_tests PRIVATE
    tm_core
    tm_session
    tm_launch
    Qt6::Core
    Qt6::Network
    Qt6::Gui
    Qt6::Network
    Catch2::Catch2WithMain
)

target_include_directories(tm_core_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

opentm_use_build_info(tm_core_tests)
opentm_target_speedup(tm_core_tests GUI CATCH2)

# the debugger window, without a display and without a console
add_executable(tm_dbg_tests
    test_debugger_window.cpp
    test_console_panel.cpp
    test_icons.cpp
    qt_app.h
    ${CMAKE_SOURCE_DIR}/src/tm_dbg/debugger_window.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_dbg/debugger_window.h
    ${CMAKE_SOURCE_DIR}/src/tm_dbg/debugger_panel.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_dbg/debugger_panel.h
    ${CMAKE_SOURCE_DIR}/src/tm_dbg/source_panel.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_dbg/source_panel.h
    ${CMAKE_SOURCE_DIR}/src/tm_dbg/target_address_dialog.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_dbg/target_address_dialog.h
    ${CMAKE_SOURCE_DIR}/src/tm_ui/load_executable_dialog.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_ui/load_executable_dialog.h
    ${CMAKE_SOURCE_DIR}/src/tm_ui/find_dialog.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_ui/find_dialog.h
    ${CMAKE_SOURCE_DIR}/src/tm_ui/app_prefs.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_ui/app_prefs.h
    ${CMAKE_SOURCE_DIR}/src/tm_ui/close_question.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_ui/close_question.h
    ${CMAKE_SOURCE_DIR}/src/tm_ui/window_layout.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_ui/window_layout.h
    ${CMAKE_SOURCE_DIR}/src/tm_ui/save_text.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_ui/save_text.h
    ${CMAKE_SOURCE_DIR}/src/tm_ui/panels/console_panel.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_ui/panels/console_panel.h
    ${CMAKE_SOURCE_DIR}/src/tm_ui/icons.cpp
    ${CMAKE_SOURCE_DIR}/src/tm_ui/icons.h
    ${CMAKE_SOURCE_DIR}/src/tm_ui/icons.qrc
)

set_target_properties(tm_dbg_tests PROPERTIES AUTOMOC ON AUTORCC ON)

target_link_libraries(tm_dbg_tests PRIVATE
    tm_core
    tm_session
    tm_launch
    Qt6::Core
    Qt6::Gui
    Qt6::Svg
    Qt6::Widgets
    Catch2::Catch2WithMain
)

target_include_directories(tm_dbg_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

target_compile_definitions(tm_dbg_tests PRIVATE OPENTM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
opentm_target_speedup(tm_dbg_tests GUI CATCH2)

include(Catch)
catch_discover_tests(tm_core_tests)
catch_discover_tests(tm_dbg_tests)
