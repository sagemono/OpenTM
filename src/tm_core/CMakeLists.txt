add_library(tm_core STATIC
    arp_lookup.cpp
    arp_lookup.h
    be_io.h
    cp_client.cpp
    cp_client.h
    deci3_codec.cpp
    dfmp_codec.cpp
    drfp_codec.cpp
    drfp_codec.h
    dbgp_codec.cpp
    dbgp_codec.h
    tsmp_codec.cpp
    sft_settings.cpp
    sft_schema.cpp
    sft_schema.h
    sft_settings.h
    target_type.h
    tcp_connection.cpp
    tcp_connection.h
    wol.cpp
    wol.h
    dbgshl_cmd.h
    tty_stream.h
    ppc_disasm.cpp
    ppc_disasm.h
    ppc_stack.cpp
    ppc_stack.h
    elf_symbols.cpp
    elf_symbols.h
    elf_image.cpp
    elf_image.h
    dwarf_line.cpp
    dwarf_line.h
    source_lookup.cpp
    source_lookup.h
    line_step.cpp
    line_step.h
)

set_target_properties(tm_core PROPERTIES AUTOMOC ON)

target_include_directories(tm_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

# Debian and Ubuntu ship capstone without a CMake config, only with a .pc file
find_package(capstone CONFIG QUIET)
if(NOT TARGET capstone::capstone)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(capstone QUIET IMPORTED_TARGET GLOBAL capstone)
    endif()
    if(TARGET PkgConfig::capstone)
        add_library(capstone::capstone ALIAS PkgConfig::capstone)
    endif()
endif()
if(NOT TARGET capstone::capstone)
    if(NOT OPENTM_FETCH_CAPSTONE)
        message(FATAL_ERROR
            "capstone not found and OPENTM_FETCH_CAPSTONE is OFF. Install capstone "
            "(libcapstone-dev, capstone-devel) or re-run with -DOPENTM_FETCH_CAPSTONE=ON.")
    endif()
    message(STATUS "capstone not found on the system - fetching it")
    include(FetchContent)
    set(BUILD_SHARED_LIBS OFF)
    set(CAPSTONE_ARCHITECTURE_DEFAULT OFF CACHE BOOL "" FORCE)
    set(CAPSTONE_PPC_SUPPORT ON CACHE BOOL "" FORCE)
    FetchContent_Declare(capstone
        GIT_REPOSITORY https://github.com/capstone-engine/capstone.git
        GIT_TAG 5.0.9
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(capstone)
    add_library(capstone::capstone ALIAS capstone_static)
endif()

target_link_libraries(tm_core
    PUBLIC
        Qt6::Core
        Qt6::Network
    PRIVATE
        capstone::capstone
)

opentm_target_speedup(tm_core NETWORK)