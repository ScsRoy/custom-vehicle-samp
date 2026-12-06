cmake_minimum_required(VERSION 3.20)

# Ensure CMP0091 is NEW so CMAKE_MSVC_RUNTIME_LIBRARY applies cleanly to all targets
# (including FetchContent subprojects like rakhook_raknet and minhook)
cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "MSVC runtime library" FORCE)

project(CustomVehSuite
    VERSION 1.1.0
    LANGUAGES CXX C
)

if (NOT WIN32)
    message(FATAL_ERROR "CustomVehSuite targets Windows (32-bit x86) only.")
endif ()

if (NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "CustomVehSuite MUST be configured as 32-bit (Win32 / x86). Re-run with: cmake -B build -A Win32")
endif ()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# ---------------------------------------------------------------------------
# External dependencies via FetchContent
# ---------------------------------------------------------------------------
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG v1.3.4
)
FetchContent_MakeAvailable(minhook)

set(RAKHOOK_INSTALL         OFF CACHE BOOL "" FORCE)
set(RAKHOOK_EXAMPLE         OFF CACHE BOOL "" FORCE)
set(RAKHOOK_TESTS           OFF CACHE BOOL "" FORCE)
set(RAKHOOK_WRAPPER_CYANIDE OFF CACHE BOOL "" FORCE)
set(RAKHOOK_WRAPPER_KTHOOK  OFF CACHE BOOL "" FORCE)
set(RAKHOOK_WRAPPER_MINHOOK ON  CACHE BOOL "" FORCE)

FetchContent_Declare(
    rakhook
    GIT_REPOSITORY https://github.com/imring/RakHook.git
    GIT_TAG master
)
FetchContent_MakeAvailable(rakhook)

FetchContent_Declare(
    samp_plugin_sdk
    GIT_REPOSITORY https://github.com/AmyrAhmady/samp-plugin-sdk.git
    GIT_TAG master
)
FetchContent_MakeAvailable(samp_plugin_sdk)

# ---------------------------------------------------------------------------
# Target 1: Client ASI Plugin (CustomVehClient.asi)
# ---------------------------------------------------------------------------
add_library(CustomVehClient SHARED
    src/logger.h
    src/logger.cpp
    src/crc32.h
    src/crc32.cpp
    src/protocol.h
    src/downloader.h
    src/downloader.cpp
    src/samp_compat.h
    src/samp_compat.cpp
    src/vehicle_loader.h
    src/vehicle_loader.cpp
    src/main.cpp
)

set_target_properties(CustomVehClient PROPERTIES
    OUTPUT_NAME "CustomVehClient"
    PREFIX ""
    SUFFIX ".asi"
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

target_include_directories(CustomVehClient PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(CustomVehClient PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    WINVER=0x0601
    _WIN32_WINNT=0x0601
)

if (MSVC)
    target_compile_options(CustomVehClient PRIVATE /W3 /EHsc /utf-8)
    set_property(TARGET CustomVehClient PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif ()

target_link_libraries(CustomVehClient PRIVATE
    rakhook::minhook
    minhook
    winhttp
    ws2_32
)

# ---------------------------------------------------------------------------
# Target 2: Server Legacy Plugin (CustomVehServer.dll for open.mp / SA-MP)
# ---------------------------------------------------------------------------
add_library(CustomVehServer SHARED
    ${samp_plugin_sdk_SOURCE_DIR}/amxplugin.cpp
    src/crc32.h
    src/crc32.cpp
    server_plugin/server_logger.h
    server_plugin/server_logger.cpp
    server_plugin/crc32_cache.h
    server_plugin/crc32_cache.cpp
    server_plugin/http_server.h
    server_plugin/http_server.cpp
    server_plugin/main.cpp
    server_plugin/CustomVehServer.def
)

set_target_properties(CustomVehServer PROPERTIES
    OUTPUT_NAME "CustomVehServer"
    PREFIX ""
    SUFFIX ".dll"
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

target_include_directories(CustomVehServer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/server_plugin
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${samp_plugin_sdk_SOURCE_DIR}
)

target_compile_definitions(CustomVehServer PRIVATE
    WIN32
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    HAVE_STDINT_H
    WINVER=0x0601
    _WIN32_WINNT=0x0601
)

if (MSVC)
    target_compile_options(CustomVehServer PRIVATE /W3 /EHsc /utf-8)
    set_property(TARGET CustomVehServer PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif ()

target_link_libraries(CustomVehServer PRIVATE
    ws2_32
)
