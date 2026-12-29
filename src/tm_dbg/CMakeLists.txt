qt_add_executable(opentm_dbg
    main.cpp
    debugger_window.cpp
    debugger_window.h
    debugger_panel.cpp
    debugger_panel.h
    source_panel.cpp
    source_panel.h
    target_address_dialog.cpp
    target_address_dialog.h
    ../tm_ui/load_executable_dialog.cpp
    ../tm_ui/load_executable_dialog.h
    ../tm_ui/find_dialog.cpp
    ../tm_ui/find_dialog.h
    ../tm_ui/app_prefs.cpp
    ../tm_ui/app_prefs.h
    ../tm_ui/close_question.cpp
    ../tm_ui/close_question.h
    ../tm_ui/window_layout.cpp
    ../tm_ui/window_layout.h
    ../tm_ui/save_text.cpp
    ../tm_ui/save_text.h
    ../tm_ui/panels/console_panel.cpp
    ../tm_ui/panels/console_panel.h
    ../tm_ui/tty_channel.h
    ../tm_ui/icons.cpp
    ../tm_ui/icons.h
    ../tm_ui/icons.qrc
)

set_target_properties(opentm_dbg PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    WIN32_EXECUTABLE ON
)

target_include_directories(opentm_dbg PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

target_link_libraries(opentm_dbg PRIVATE
    tm_core
    tm_session
    tm_launch
    Qt6::Core
    Qt6::Gui
    Qt6::Svg
    Qt6::Widgets
)

opentm_target_speedup(opentm_dbg GUI)
