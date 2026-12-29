# what the target manager, the debugger and the tray have in common
add_library(tm_ui STATIC
    about_dialog.cpp
    about_dialog.h
    app_prefs.cpp
    app_prefs.h
    app_style.cpp
    app_style.h
    close_question.cpp
    close_question.h
    find_dialog.cpp
    find_dialog.h
    icons.cpp
    icons.h
    load_executable_dialog.cpp
    load_executable_dialog.h
    save_text.cpp
    save_text.h
    tty_channel.h
    window_layout.cpp
    window_layout.h

    panels/console_panel.cpp
    panels/console_panel.h

    icons.qrc
)

set_target_properties(tm_ui PROPERTIES
    AUTOMOC ON
    AUTORCC ON
)

target_include_directories(tm_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

target_link_libraries(tm_ui
    PUBLIC
        tm_core
        tm_session
        Qt6::Core
        Qt6::Gui
        Qt6::Svg
        Qt6::Widgets
)

opentm_use_build_info(tm_ui)
opentm_target_speedup(tm_ui WIDGETS)
