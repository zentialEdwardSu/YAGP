cmake_minimum_required(VERSION 3.21)
# Ninja/Makefiles take the compiler, linker and SDK paths from the environment,
# so outside a VS developer shell CMake picks up whatever link/ld is on PATH
# (e.g. MinGW's ld.exe) and the compiler check fails cryptically. The Visual
# Studio generator finds MSVC by itself: use `cmake --preset release` instead.
if(CMAKE_GENERATOR MATCHES "Ninja|Makefiles" AND "$ENV{OS}" STREQUAL "Windows_NT"
   AND NOT DEFINED ENV{VCINSTALLDIR})
    message(FATAL_ERROR
        "Generator '${CMAKE_GENERATOR}' needs a Visual Studio developer shell (VCINSTALLDIR is not set).\n"
        "From a normal shell use the Visual Studio generator instead:\n"
        "  cmake --preset release\n"
        "  cmake --build --preset release")
endif()
project(YAGP LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "YAGP targets Windows 10/11 with MSVC (the SDK's dcomp.h is C++ only).")
endif()
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()
# Static CRT: one self-contained exe, no VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(YAGP_WARNINGS_AS_ERRORS "Treat first-party compiler warnings as errors (/WX)" OFF)

set(YAGP_WARN_FLAGS /W4 /utf-8)
if(YAGP_WARNINGS_AS_ERRORS)
    list(APPEND YAGP_WARN_FLAGS /WX)
endif()

# giflib decoder only (MIT). The tarball has no CMakeLists.txt, so
# FetchContent_MakeAvailable just downloads/extracts it and we build the five
# decoder sources ourselves. Offline: -DFETCHCONTENT_SOURCE_DIR_GIFLIB=<dir>.
include(FetchContent)
FetchContent_Declare(giflib
    URL "https://sourceforge.net/projects/giflib/files/giflib-5.2.2.tar.gz/download"
        "https://downloads.sourceforge.net/project/giflib/giflib-5.2.2.tar.gz"
    DOWNLOAD_NAME giflib-5.2.2.tar.gz
    URL_HASH SHA256=be7ffbd057cadebe2aa144542fd90c6838c6a083b5e8a9048b8ee3b66b29d5fb
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(giflib)
set(GIFLIB_DIR ${giflib_SOURCE_DIR})
add_library(giflib STATIC
    ${GIFLIB_DIR}/dgif_lib.c ${GIFLIB_DIR}/gif_err.c ${GIFLIB_DIR}/gifalloc.c
    ${GIFLIB_DIR}/gif_hash.c ${GIFLIB_DIR}/openbsd-reallocarray.c)
target_include_directories(giflib PUBLIC ${GIFLIB_DIR})
target_compile_definitions(giflib PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS)
target_compile_options(giflib PRIVATE /W0)

# Lua 5.4 (MIT) for motion scripts. Only the core and the libraries scripts may
# use are compiled: io, os, package, debug and linit.c are left out entirely, so
# the sandbox cannot be escaped by re-opening them. Offline:
# -DFETCHCONTENT_SOURCE_DIR_LUA=<dir>.
FetchContent_Declare(lua
    URL "https://www.lua.org/ftp/lua-5.4.7.tar.gz"
    URL_HASH SHA256=9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(lua)
set(LUA_DIR ${lua_SOURCE_DIR}/src)
set(LUA_CORE lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes
    lparser lstate lstring ltable ltm lundump lvm lzio
    lauxlib lbaselib lcorolib lmathlib ltablib lutf8lib)
list(TRANSFORM LUA_CORE PREPEND ${LUA_DIR}/)
list(TRANSFORM LUA_CORE APPEND .c)
# lstrlib with a work limit on pattern matching, which the instruction-count
# hook cannot interrupt (see cmake/patch_lstrlib.cmake).
set(LSTRLIB_YAGP ${CMAKE_CURRENT_BINARY_DIR}/lstrlib_yagp.c)
add_custom_command(OUTPUT ${LSTRLIB_YAGP}
    COMMAND ${CMAKE_COMMAND} -DIN=${LUA_DIR}/lstrlib.c -DOUT=${LSTRLIB_YAGP}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/patch_lstrlib.cmake
    DEPENDS ${LUA_DIR}/lstrlib.c ${CMAKE_CURRENT_SOURCE_DIR}/cmake/patch_lstrlib.cmake
    COMMENT "Patching lstrlib.c with the pattern-matching step limit")
add_library(lua STATIC ${LUA_CORE} ${LSTRLIB_YAGP})
target_include_directories(lua PUBLIC ${LUA_DIR})
target_compile_definitions(lua PRIVATE _CRT_SECURE_NO_WARNINGS)
target_compile_options(lua PRIVATE /W0)

# rxi/log.c (MIT): small logging core used by the app and the Lua host. The
# commit is pinned and the archive hash verified. Offline:
# -DFETCHCONTENT_SOURCE_DIR_RXILOG=<dir containing src/log.c>.
FetchContent_Declare(rxilog
    URL "https://github.com/rxi/log.c/archive/f9ea34994bd58ed342d2245cd4110bb5c6790153.tar.gz"
    URL_HASH SHA256=0e1b70940986c16a8cb7ca322680b3c7614f769bc477c5b90e68a42aecc77ff6
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(rxilog)
add_library(rxilog STATIC ${rxilog_SOURCE_DIR}/src/log.c)
target_include_directories(rxilog PUBLIC ${rxilog_SOURCE_DIR}/src)
target_compile_definitions(rxilog PRIVATE _CRT_SECURE_NO_WARNINGS)
target_compile_options(rxilog PRIVATE /W0)

# libyaml 0.2.5 (MIT): strict group manifest parser. The archive is pinned and
# verified. Offline: -DFETCHCONTENT_SOURCE_DIR_YAML=<dir with CMakeLists.txt>.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "libyaml requires an old policy minimum" FORCE)
FetchContent_Declare(yaml
    URL "https://github.com/yaml/libyaml/archive/refs/tags/0.2.5.tar.gz"
    URL_HASH SHA256=FA240DBF262BE053F3898006D502D514936C818E422AFDCF33921C63BED9BF2E
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "Disable third-party tests" FORCE)
FetchContent_MakeAvailable(yaml)
if(TARGET yaml)
    target_compile_options(yaml PRIVATE /W0)
    set_property(DIRECTORY "${yaml_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)
endif()

# stb_image v2.30 is vendored under third_party/ (MIT/public domain): still
# PNG/JPG/JPEG decoding only; giflib remains the animated-GIF decoder.
set_source_files_properties(stb_image.c PROPERTIES COMPILE_OPTIONS "/W0")

# UI language for i18n.h: zh_CN (default) or en.
set(YAGP_LANG "zh_CN" CACHE STRING "UI language (zh_CN, en)")
set_property(CACHE YAGP_LANG PROPERTY STRINGS zh_CN en)
if(YAGP_LANG STREQUAL "en")
    set(YAGP_LANG_DEFINE YAGP_LANG_EN)
elseif(YAGP_LANG STREQUAL "zh_CN")
    set(YAGP_LANG_DEFINE YAGP_LANG_ZH_CN)
else()
    message(FATAL_ERROR "Unknown YAGP_LANG '${YAGP_LANG}' (expected zh_CN or en)")
endif()

include(cmake/builtin_scripts.cmake)
set(YAGP_ENGINE_SOURCES
    engine.c assets.c file_compose.c compose.c dispatcher.cpp desktop.c media.cpp overlay.c clip.c clip_path.c cursor_hook.c
    gif_stream.c frame_cache.c still_image.c stb_image.c group.c
    applog.c dx11_renderer.cpp input_fsm.c monitors.c script.c contacts.c transform.c)
set(YAGP_SYSTEM_LIBS user32 gdi32 shell32 shcore ole32 advapi32 d3d11 dxgi dcomp dwmapi windowsapp)

add_library(libyagp STATIC ${YAGP_ENGINE_SOURCES})
add_library(libyagp_shared SHARED ${YAGP_ENGINE_SOURCES})
add_library(YAGP::static ALIAS libyagp)
add_library(YAGP::shared ALIAS libyagp_shared)
set_target_properties(libyagp PROPERTIES OUTPUT_NAME libyagp_static EXPORT_NAME static)
set_target_properties(libyagp_shared PROPERTIES OUTPUT_NAME libyagp EXPORT_NAME shared)
target_compile_definitions(libyagp PUBLIC YAGP_STATIC)
target_compile_definitions(libyagp_shared PRIVATE YAGP_EXPORTS)
foreach(target libyagp libyagp_shared)
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_include_directories(${target} PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:include>"
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(${target} PRIVATE "$<BUILD_INTERFACE:giflib;lua;rxilog;yaml>" ${YAGP_SYSTEM_LIBS})
endforeach()
# Include the decoder, parser, log and Lua objects in the distributed .lib.
set_property(TARGET libyagp PROPERTY STATIC_LIBRARY_OPTIONS
    "$<TARGET_FILE:giflib>" "$<TARGET_FILE:lua>" "$<TARGET_FILE:rxilog>" "$<TARGET_FILE:yaml>")

add_executable(yagp_cli WIN32 main.c cli_menu.c cli_compose.c config.c cli_state.c dialogs.c presets.rc app.manifest)
target_link_libraries(yagp_cli PRIVATE libyagp giflib rxilog yaml comdlg32)
foreach(target libyagp libyagp_shared yagp_cli)
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00 YAGP_RUNTIME ${YAGP_LANG_DEFINE})
    target_compile_options(${target} PRIVATE ${YAGP_WARN_FLAGS} /GS /guard:cf
        $<$<COMPILE_LANGUAGE:CXX>:/EHsc>)
endforeach()
foreach(target libyagp_shared yagp_cli)
    target_link_options(${target} PRIVATE /GUARD:CF /DYNAMICBASE /NXCOMPAT
        $<$<NOT:$<CONFIG:Debug>>:/OPT:REF /OPT:ICF>)
endforeach()
set_property(TARGET yagp_cli libyagp_shared PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
install(TARGETS libyagp libyagp_shared EXPORT YAGPTargets RUNTIME DESTINATION bin ARCHIVE DESTINATION lib)
install(EXPORT YAGPTargets NAMESPACE YAGP:: DESTINATION lib/cmake/YAGP FILE YAGPConfig.cmake)
install(TARGETS yagp_cli RUNTIME DESTINATION bin)
install(FILES include/yagp.h DESTINATION include)
install(FILES LICENSE THIRD_PARTY_NOTICES.md DESTINATION share/yagp)
install(FILES third_party/concurrentqueue/LICENSE.md DESTINATION share/yagp RENAME concurrentqueue-LICENSE.md)

# ---- tests (CTest) ----------------------------------------------------------
enable_testing()

# Pure-logic unit tests: transform, contacts, input_fsm, clip_path, monitors.
add_executable(test_core EXCLUDE_FROM_ALL
    tests/test_core.c transform.c contacts.c input_fsm.c clip_path.c monitors.c)
target_include_directories(test_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_core PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_compile_options(test_core PRIVATE ${YAGP_WARN_FLAGS})
target_link_libraries(test_core PRIVATE user32 shcore)
add_test(NAME core COMMAND test_core)

# Lua host, sandbox, event/filter, follower, and preset regression tests.
add_executable(test_script EXCLUDE_FROM_ALL
    tests/test_script.c script.c monitors.c contacts.c)
target_include_directories(test_script PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_script PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS
    YAGP_SCRIPT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/scripts" ${YAGP_LANG_DEFINE})
target_compile_options(test_script PRIVATE ${YAGP_WARN_FLAGS})
target_link_libraries(test_script PRIVATE lua rxilog user32 shcore)
add_test(NAME script COMMAND test_script)

# Compose YAML manifest parser and path-security tests.
add_executable(test_compose EXCLUDE_FROM_ALL tests/test_compose.c compose.c)
target_include_directories(test_compose PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_compose PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS
    YAGP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(test_compose PRIVATE ${YAGP_WARN_FLAGS})
target_link_libraries(test_compose PRIVATE yaml)
add_test(NAME compose COMMAND test_compose)

# Config v1-v4 parser, sanitization, and round-trip tests.
add_executable(test_config EXCLUDE_FROM_ALL tests/test_config.c config.c cli_state.c)
target_include_directories(test_config PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_config PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS YAGP_CONFIG_TEST)
target_compile_options(test_config PRIVATE ${YAGP_WARN_FLAGS})
target_link_libraries(test_config PRIVATE rxilog shell32 ole32)
add_test(NAME config COMMAND test_config)

# Group import, atomic rollback, visibility, and template tests.
add_executable(test_group EXCLUDE_FROM_ALL tests/test_group.c group.c cli_compose.c compose.c applog.c)
target_include_directories(test_group PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_group PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS ${YAGP_LANG_DEFINE})
target_compile_options(test_group PRIVATE ${YAGP_WARN_FLAGS})
target_link_libraries(test_group PRIVATE giflib rxilog yaml)
add_test(NAME group COMMAND test_group)

# File-output, rollover, cap, concurrency, and console tests for applog.c.
add_executable(test_applog EXCLUDE_FROM_ALL tests/test_applog.c applog.c)
target_include_directories(test_applog PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_applog PRIVATE _CRT_SECURE_NO_WARNINGS YAGP_APPLOG_TEST
    YAGP_APPLOG_LIMIT=8192)
target_compile_options(test_applog PRIVATE ${YAGP_WARN_FLAGS})
target_link_libraries(test_applog PRIVATE rxilog)
add_test(NAME applog COMMAND test_applog)

# Exercise the real CLI menus without starting a tray or displaying dialogs.
add_executable(test_cli_menu EXCLUDE_FROM_ALL tests/test_cli_menu.c cli_menu.c app.manifest)
target_include_directories(test_cli_menu PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_cli_menu PRIVATE UNICODE _UNICODE YAGP_RUNTIME ${YAGP_LANG_DEFINE}
    YAGP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(test_cli_menu PRIVATE ${YAGP_WARN_FLAGS})
target_link_libraries(test_cli_menu PRIVATE libyagp giflib rxilog)
add_test(NAME cli_menu COMMAND test_cli_menu)
set_tests_properties(cli_menu PROPERTIES LABELS yagp RUN_SERIAL TRUE TIMEOUT 30)

# Private fault injection. These switches do not enter either distributed library.
add_executable(test_resources EXCLUDE_FROM_ALL tests/test_resources.c dx11_renderer.cpp
    cursor_hook.c gif_stream.c frame_cache.c still_image.c stb_image.c)
target_include_directories(test_resources PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_definitions(test_resources PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS NOMINMAX
    WIN32_LEAN_AND_MEAN YAGP_RESOURCE_TEST YAGP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(test_resources PRIVATE ${YAGP_WARN_FLAGS})
target_link_libraries(test_resources PRIVATE giflib rxilog ${YAGP_SYSTEM_LIBS})
add_test(NAME resources COMMAND test_resources)
set_tests_properties(resources PROPERTIES LABELS yagp RUN_SERIAL TRUE TIMEOUT 30)

# Media decoder helpers driven by tests/test_media.py.
add_executable(gif_dump EXCLUDE_FROM_ALL tests/gif_dump.c gif_stream.c frame_cache.c still_image.c stb_image.c)
target_include_directories(gif_dump PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_definitions(gif_dump PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_compile_options(gif_dump PRIVATE ${YAGP_WARN_FLAGS})
target_link_libraries(gif_dump PRIVATE giflib user32 shell32 ole32)

add_executable(image_dump EXCLUDE_FROM_ALL tests/image_dump.c still_image.c stb_image.c)
target_include_directories(image_dump PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_definitions(image_dump PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_compile_options(image_dump PRIVATE ${YAGP_WARN_FLAGS})

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_test(NAME media
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_media.py
                $<TARGET_FILE:gif_dump> $<TARGET_FILE:image_dump>)
    set_tests_properties(media PROPERTIES LABELS "yagp")
endif()
set_tests_properties(core script compose config group applog PROPERTIES LABELS "yagp")

# Verify that an external host only needs the public header and library.
foreach(kind static shared)
    set(host test_embed_${kind})
    add_executable(${host} EXCLUDE_FROM_ALL tests/test_engine.c app.manifest)
    target_include_directories(${host} PRIVATE include)
    target_compile_definitions(${host} PRIVATE YAGP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(${host} PRIVATE ${YAGP_WARN_FLAGS})
    if(kind STREQUAL "static")
        add_dependencies(${host} libyagp)
        target_compile_definitions(${host} PRIVATE YAGP_STATIC)
        target_link_libraries(${host} PRIVATE "$<TARGET_FILE:libyagp>" ${YAGP_SYSTEM_LIBS})
    else()
        target_link_libraries(${host} PRIVATE libyagp_shared)
    endif()
    add_test(NAME embed_${kind} COMMAND ${host})
    set_tests_properties(embed_${kind} PROPERTIES LABELS yagp TIMEOUT 30 RUN_SERIAL TRUE)
endforeach()

add_executable(yagp_host EXCLUDE_FROM_ALL example/host.c app.manifest)
target_link_libraries(yagp_host PRIVATE YAGP::shared)
target_compile_options(yagp_host PRIVATE ${YAGP_WARN_FLAGS})
add_test(NAME desktop_example COMMAND yagp_host "${CMAKE_CURRENT_SOURCE_DIR}/example/legacy-demo/desktop.compose" 300)
add_test(NAME desktop_cli COMMAND yagp_cli --preview-ms 300 "${CMAKE_CURRENT_SOURCE_DIR}/example/legacy-demo/desktop.compose")
set_tests_properties(desktop_example desktop_cli PROPERTIES LABELS yagp TIMEOUT 20 RUN_SERIAL TRUE)
add_dependencies(test_embed_static libyagp_shared)
